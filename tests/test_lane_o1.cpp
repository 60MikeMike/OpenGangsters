// (wave 43, 2026-11-24): KILL-PARTY-PICKUP - a party man takes the Kill when its hunter
// dies at the door (capture C30). Retail's entry 0x665A90 fights the hunter AND his
// live +0x114 party against the building's defenders, head against head until a side is empty
// (0x40385F appends the attackers, @0x666429..0x66644F the roll). A head who falls runs his
// vt+0x30 (class 31 0x496FF0, class 28 0x4C7700): his first live +0x114 man takes a copy of his
// order queue (0x4C8450: 0x567220 over the current order, 0x569660 the pending list) and the
// rest of the team (+0xBC := the new head). The hunter's 0x4D6E40 phase 3 sets phase 4 before
// the entry (@0x4D7930), so the copy is at phase 4: whoever holds the order strikes 0x4E0220 on
// his next exec (@0x4D794F), then phase 2's dead test runs the cascade at 200.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool o1_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct O1Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers into the table members.
std::unique_ptr<O1Ctx> o1_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<O1Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

// ---- the generated idle city wired as the app wires it ('s n4_boot_app) ----

bool o1_env(const char* name) {
#if defined(_MSC_VER)
    char buf[16];
    std::size_t len = 0;
    return getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0;
#else
    return std::getenv(name) != nullptr;
#endif
}

struct O1Gen {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
    std::optional<goc::data::GameConstants> constants;
    std::optional<goc::data::CharGenTable> chargen;
    std::optional<goc::data::CrimeTable> crime;
    std::optional<goc::data::IntTable> suspicion;
};

O1Gen& o1_gen() {
    static O1Gen f = [] {
        O1Gen x;
        std::error_code ec;
        const fs::path root(GOC_GAME_ROOT);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool, x.hor_pool);
        x.names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
        x.constants = goc::data::GameConstants::load_from_dir((root / "Data").string());
        x.chargen = goc::data::CharGenTable::load(
            (root / "Data" / "Character Generation.xtx").string());
        x.crime = goc::data::CrimeTable::load_from_dir((root / "Data").string());
        {
            std::ifstream sf(root / "Data" / "Business Suspicion.xtx", std::ios::binary);
            if (sf) {
                const std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(sf),
                                                    std::istreambuf_iterator<char>()};
                const std::vector<std::uint8_t> dec = goc::data::xtx_decode(raw);
                x.suspicion =
                    goc::data::IntTable::parse(std::string(dec.begin(), dec.end()), 15);
            }
        }
        x.ok = x.names.has_value() && x.crime.has_value() && x.suspicion.has_value();
        return x;
    }();
    return f;
}

std::optional<World> o1_boot_generated(std::uint32_t seed) {
    O1Gen& f = o1_gen();
    if (!f.ok) return std::nullopt;
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool loaded = a.load(vfs);
    (void)loaded;
    goc::core::CityGenParams p;   // test_sg4.cpp's boot_generated (the app's defaults)
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    p.difficulty = 1;
    p.ai_difficulty = 1;
    p.starting_cash = 6000;
    p.starting_crew = 6;
    auto r = goc::core::generate_city(
        p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names, f.ver_pool, f.hor_pool,
        f.constants ? &*f.constants : nullptr, f.chargen ? &*f.chargen : nullptr, &*f.crime,
        &*f.suspicion);
    if (!r) return std::nullopt;
    World w;
    if (a.actions) w.set_actions_table(&*a.actions);
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.crime_table) w.set_crime_table(&*a.crime_table);
    if (a.game_constants) w.set_constants(&*a.game_constants);
    if (a.suspicion_table) w.set_suspicion_table(&*a.suspicion_table);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.chargen_table) w.set_chargen_table(&*a.chargen_table);
    if (a.hoods_table) w.set_hoods_table(&*a.hoods_table);
    if (a.names_dat) w.set_names(&*a.names_dat);
    w.set_economics_table(a.econ ? &*a.econ : nullptr);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    if (!w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                          std::move(r->entities), r->victory))
        return std::nullopt;
    w.set_economy_strength(100);
    w.set_opponents_ai(1);
    w.set_ticks_per_week(24000);
    w.scheduler().set_speed_level(4);
    return w;
}

const Order* o1_current(const World& w, std::size_t i) {
    const auto* q = w.orders().queue(i);
    return q ? q->current() : nullptr;
}

}  // namespace

// The staged entry (Scene1, the app's combat and Crime tables). A tag-28 head of one gang holds a
// Kill (crew 4) on a rival's man indoors with a party of three of his gang; one rival hood defends
// the house. The head has firearms 0, so he loses his round (`0 > rand % d` never holds,
// @0x66644F); his men carry stealth 255, so the attackers' max +0xB0 drives E below zero and the
// denominator to its floor 1 (roll 0): each of them wins his round. Retail (0x665A90 with the
// party on the attacking list, 0x496FF0 / 0x4C7700 -> 0x4C8450): the head falls, his first live
// man takes his order at phase 4 and the other two, cuts the defender down, and strikes the target
// on his next exec (0x4E0220 from @0x4D794F). Before the port the head fought alone and the order
// died with him: the target and the defender stood.
GOC_TEST(o1_kill_party_man_takes_the_order_when_the_hunter_falls_at_the_door) {
    if (!o1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = o1_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    auto& mv = w.movement();
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());

    // The hunter: a tag-28 head (class 28: 0x4C7700 is his vt+0x30) standing outdoors.
    std::size_t hunter = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hunter == SIZE_MAX; ++i) {
        const Entity& p = all[i];
        if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 28 &&
            p.type_index == 28 && p.gang >= 0 && p.gang < 4 && p.squad.empty() &&
            p.squad_leader1 == 0 && mv.walkable(p.fine_col, p.fine_row) &&
            w.designated_boss_index1(static_cast<std::size_t>(p.gang)) != i + 1)
            hunter = i;
    }
    EXPECT(hunter != SIZE_MAX);
    if (hunter == SIZE_MAX) return;
    const int hg = all[hunter].gang;

    // A plain business master (no premises: E = 105, one position) with a doorstep.
    Cell* house = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (mv.walkable(c.fine_col, c.fine_row)) continue;
        bool doorstep = false;
        for (int dy = -2; dy <= 2 && !doorstep; ++dy)
            for (int dx = -2; dx <= 2 && !doorstep; ++dx)
                if (mv.walkable(c.fine_col + dx, c.fine_row + dy)) doorstep = true;
        if (doorstep) { house = &c; break; }
    }
    EXPECT(house != nullptr);
    if (!house) return;
    const auto in_house = [&](const Entity& p) {
        const Cell* c = grid->at(p.fine_col, p.fine_row);
        if (!c) return false;
        return c == house || (c->master_col == house->fine_col && c->master_row == house->fine_row);
    };

    // The target (re-tagged 26: never defends, 0x665A90's collector takes 0x1C / 0x1D / 0x1F)
    // and one defending hood, both of one rival gang at War with the hunter's.
    std::size_t target = SIZE_MAX, defender = SIZE_MAX;
    int rg = -1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || p.raw_tag != 29) continue;
        if (p.gang < 0 || p.gang > 3 || p.gang == hg) continue;
        if (rg < 0) rg = p.gang;
        if (p.gang != rg) continue;
        if (target == SIZE_MAX) target = i;
        else if (defender == SIZE_MAX) defender = i;
    }
    EXPECT(target != SIZE_MAX && defender != SIZE_MAX);
    if (target == SIZE_MAX || defender == SIZE_MAX) return;
    all[target].raw_tag = 26;
    for (const std::size_t i : {target, defender}) {
        all[i].fine_col = house->fine_col;
        all[i].fine_row = house->fine_row;
        w.orders().clear(i);
    }
    all[defender].firearms = 200;
    gangs[static_cast<std::size_t>(rg)].stance[static_cast<std::size_t>(hg)] =
        goc::core::kStanceWar;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != target && i != defender && i != hunter && all[i].on_map() &&
            all[i].kind == EntityKind::Person && in_house(all[i]))
            all[i].custody = true;   // nobody else inside

    // Park the hunter on the doorstep ring; his party of three on his cell.
    bool placed = false;
    for (int r = 1; r <= 3 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(house->fine_col + dx, house->fine_row + dy)) {
                    all[hunter].fine_col = static_cast<std::uint16_t>(house->fine_col + dx);
                    all[hunter].fine_row = static_cast<std::uint16_t>(house->fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);
    std::vector<std::uint32_t> party;
    for (std::size_t i = 0; i < all.size() && party.size() < 3; ++i) {
        const Entity& p = all[i];
        if (i == hunter || p.kind != EntityKind::Person || !p.alive || !p.on_map()) continue;
        if (p.gang != hg || (p.raw_tag != 29 && p.raw_tag != 28) || p.type_index == 31) continue;
        if (!p.squad.empty() || p.squad_leader1 != 0) continue;
        if (w.designated_boss_index1(static_cast<std::size_t>(hg)) == i + 1) continue;
        party.push_back(static_cast<std::uint32_t>(i) + 1);
    }
    EXPECT_EQ(party.size(), 3u);
    if (party.size() != 3) return;
    for (const std::uint32_t m1 : party) {
        Entity& m = all[m1 - 1];
        w.orders().clear(m1 - 1);
        m.fine_col = all[hunter].fine_col;
        m.fine_row = all[hunter].fine_row;
        m.firearms = 255;
        m.stealth = 255;
        m.weapon = 9;
    }
    all[hunter].firearms = 0;
    all[hunter].stealth = 0;
    all[hunter].weapon = 9;   // armed: 0x4D6E40 phase 0 keeps the Kill
    // One of the hunter's gang has just seen the target (person +0x5C + gang): the Kill walks in
    // (case (v)).
    all[target].seen_cooldown[static_cast<std::size_t>(hg)] = 166;

    Order o;
    o.kind = OrderKind::KillPerson;
    o.crew = 4;
    o.target_index1 = static_cast<std::uint32_t>(target) + 1;
    o.target_id = all[target].id;
    w.orders().clear(hunter);
    w.orders().assign(hunter, o);
    w.orders().form_squad(hunter, party, const_cast<goc::core::EntityStore&>(w.entities()));
    EXPECT_EQ(all[hunter].squad.size(), 3u);

    const std::size_t heir = party[0] - 1;   // the first live man on the +0x114 list
    bool heir_held_strike = false;
    std::size_t team_at_fall = SIZE_MAX;
    int t = 0;
    for (; t < 4000; ++t) {
        w.debug_run_ticks(1);
        if (!all[hunter].alive && team_at_fall == SIZE_MAX) team_at_fall = all[heir].squad.size();
        if (const Order* ho = o1_current(w, heir))
            if (ho->kind == OrderKind::KillPerson && ho->target_index1 == target + 1 &&
                ho->phase() == 6)   // kOrderPhaseKillStrike (retail phase 4)
                heir_held_strike = true;
        if (!all[hunter].alive && !all[target].alive) break;
        if (!all[hunter].alive && !all[heir].alive) break;
    }
    // Let the heir's exec finish the order (phase 2's dead test).
    for (int k = 0; k < 20; ++k) w.debug_run_ticks(1);
    const Order* left = o1_current(w, heir);
    std::printf("  after %d ticks: hunter alive %d, heir alive %d (held the strike %d), defender "
                "alive %d, target alive %d; heir's team %zu\n",
                t, all[hunter].alive ? 1 : 0, all[heir].alive ? 1 : 0, heir_held_strike ? 1 : 0,
                all[defender].alive ? 1 : 0, all[target].alive ? 1 : 0, team_at_fall);
    EXPECT(!all[hunter].alive);   // the head lost his round
    EXPECT(all[heir].alive);
    // (The copy's phase 4 is seen only when the heir's slot runs after the hunter's tick; in C30
    // party man 5502 struck in the same tick. Printed, not pinned.)
    EXPECT(!all[defender].alive); // the party fought on (0x665A90's attacking list)
    EXPECT(!all[target].alive);   // the heir struck (0x4E0220)
    EXPECT(!(left && left->kind == OrderKind::KillPerson && left->target_index1 == target + 1));
    // The other two men joined the heir's team (+0xBC := the new head, @0x497652; the recode's
    // members leave the live squad again once his queue runs dry, as 0x4C5D70 releases them, so
    // the durable mark is +0xBC, head_index1). The heir runs the order himself (no member).
    for (std::size_t k = 1; k < party.size(); ++k)
        EXPECT_EQ(all[party[k] - 1].head_index1, static_cast<std::uint32_t>(heir) + 1);
    EXPECT_EQ(all[heir].squad_leader1, 0u);
}

// Diagnostic (GOC_O1_DIAG=1): the generated idle cities (the app's tables wired before
// load_generated); every rival man holding a Kill on the human's boss, his party (+0x114) and
// what became of the order when he fell.
GOC_TEST(o1_diag_generated_idle_boss_kill_party) {
    if (!o1_env("GOC_O1_DIAG")) {
        std::printf("  (skipped: set GOC_O1_DIAG=1 to run)\n");
        return;
    }
    for (const std::uint32_t seed : {20260715u, 424242u, 0x0FA5073Bu, 0x13780E46u}) {
        auto w = o1_boot_generated(seed);
        EXPECT(w.has_value());
        if (!w || !w->grid()) continue;
        std::size_t human = 0;
        for (std::size_t g = 0; g < w->gangs().size(); ++g)
            if (w->gangs()[g].human) human = g;
        const std::uint32_t boss1 = w->designated_boss_index1(human);
        if (!boss1) continue;
        struct Seen { int week; std::size_t party; bool dead; };
        std::map<std::size_t, Seen> hunters;
        int guard = 0, boss_wk = -1;
        while (w->week() < 14 && w->outcome() == goc::core::Outcome::None && ++guard < 400000) {
            w->advance(0.25);
            const auto& all = w->entities().all();
            if (boss_wk < 0 && !all[boss1 - 1].alive) boss_wk = static_cast<int>(w->week());
            for (std::size_t i = 0; i < all.size(); ++i) {
                const Entity& e = all[i];
                if (e.kind != EntityKind::Person || e.gang < 0 || e.gang > 3 ||
                    e.gang == static_cast<int>(human))
                    continue;
                const Order* o = o1_current(*w, i);
                const bool holds = e.alive && o && o->kind == OrderKind::KillPerson &&
                                   o->target_index1 == boss1 && e.squad_leader1 == 0;
                auto it = hunters.find(i);
                if (holds && it == hunters.end()) {
                    hunters[i] = {static_cast<int>(w->week()), e.squad.size(), false};
                    std::printf("    wk %u g%d #%zu tag %u holds the boss Kill ph %d, party %zu\n",
                                w->week(), e.gang, i, static_cast<unsigned>(e.raw_tag),
                                o->phase(), e.squad.size());
                } else if (it != hunters.end() && !it->second.dead && !e.alive) {
                    it->second.dead = true;
                    std::printf("    wk %u g%d #%zu fell (party %zu at the order); boss alive %d\n",
                                w->week(), e.gang, i, it->second.party,
                                all[boss1 - 1].alive ? 1 : 0);
                }
            }
        }
        std::printf("  seed %u: boss died wk %d, end wk %u outcome %d\n", seed, boss_wk,
                    w->week(), static_cast<int>(w->outcome()));
    }
}

// The generated idle city (C25's seed 0x0FA5073B, the app's tables wired before load_generated as
// game/session.cpp does; the boot). The rivals' boss Kills (task 60, crew 4) run with a
// party of three (+0x114, 0x48FF60). Every party-backed hunter of the boss who falls at the boss's
// door must leave the order with a man of his party (0x496FF0 / 0x4C7700 -> 0x4C8450), unless the
// boss is struck or the whole party fell with him (C30 attempts 1 and 2). Before the port the
// order died with the hunter and his party walked away: the C25 seed's hunters fell at the door
// in weeks 7-13 with their parties alive and the boss stood to week 13 (retail C25: struck at the
// first week's attempt, C30: at the second).
GOC_TEST(o1_generated_idle_boss_kill_hunter_falls_party_keeps_the_order) {
    if (!o1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = o1_boot_generated(0x0FA5073Bu);
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;
    const std::uint32_t boss1 = w->designated_boss_index1(human);
    EXPECT(boss1 != 0u);
    if (!boss1) return;
    const auto near_boss_house = [&](const Entity& e) {
        const Entity& b = w->entities().all()[boss1 - 1];
        const Cell* c = w->grid()->at(b.fine_col, b.fine_row);
        int mc = b.fine_col, mr = b.fine_row;
        if (c && c->master_col != 0xFFFF) {
            mc = c->master_col;
            mr = c->master_row;
        }
        return std::max(std::abs(static_cast<int>(e.fine_col) - mc),
                        std::abs(static_cast<int>(e.fine_row) - mr)) <= 3;
    };
    struct Hunt { std::vector<std::uint32_t> party; bool done = false; };
    std::map<std::size_t, Hunt> hunts;
    int falls = 0, kept = 0, struck = 0, wiped = 0, lost = 0, boss_wk = -1;
    int guard = 0;
    while (w->week() < 14 && w->outcome() == goc::core::Outcome::None && ++guard < 400000) {
        w->advance(0.25);
        const auto& all = w->entities().all();
        const bool boss_dead = !all[boss1 - 1].alive;
        if (boss_dead && boss_wk < 0) boss_wk = static_cast<int>(w->week());
        for (auto& [i, h] : hunts) {
            if (h.done || all[i].alive) continue;
            h.done = true;
            if (h.party.empty() || !near_boss_house(all[i])) continue;
            ++falls;
            bool holder = false, any_alive = false;
            for (const std::uint32_t m1 : h.party) {
                const Entity& m = all[m1 - 1];
                if (!m.alive) continue;
                any_alive = true;
                const Order* o = o1_current(*w, m1 - 1);
                if (o && o->kind == OrderKind::KillPerson && o->target_index1 == boss1 &&
                    m.squad_leader1 == 0)
                    holder = true;
            }
            if (boss_dead) ++struck;
            else if (holder) ++kept;
            else if (!any_alive) ++wiped;
            else ++lost;
        }
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (!e.alive || e.kind != EntityKind::Person || e.squad_leader1 != 0) continue;
            if (e.gang < 0 || e.gang > 3 || e.gang == static_cast<int>(human)) continue;
            const Order* o = o1_current(*w, i);
            if (!o || o->kind != OrderKind::KillPerson || o->target_index1 != boss1) continue;
            Hunt& h = hunts[i];
            h.done = false;
            h.party = e.squad;   // the latest party he leads
        }
        if (boss_dead) break;
    }
    std::printf("  boss died wk %d; party-backed hunters fallen at the door %d: boss struck %d, "
                "order kept by the party %d, party wiped %d, order lost %d\n",
                boss_wk, falls, struck, kept, wiped, lost);
    EXPECT(falls > 0);      // the case arises on this seed
    EXPECT_EQ(lost, 0);     // 0x4C8450: the order never dies with a hunter whose party stands
}
