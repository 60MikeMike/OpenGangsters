// Violence/sabotage executor tests (A3): shoot, assault/intimidate attitude
// effects, kidnap-to-hideout, tail distance keeping, guard engagement, and
// the business damage models (raid till grab, torch LV burn-out + closure).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    goc::core::World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers INTO this struct's table
// members, so Ctx must never move after set_*_table.
std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

std::size_t find_gangster(goc::core::World& w, std::size_t skip = SIZE_MAX) {
    // Prefer a FIELD unit standing on a walkable cell: the authored sections
    // 6-9 rosters now spawn at scenario start (scenario/victory lane), so the
    // store also carries HQ-interior members whose long walk out of the
    // building would distort these order-executor timings.
    auto& mv = w.movement();
    const auto& all = w.entities().all();
    for (int outdoor = 1; outdoor >= 0; --outdoor) {
        for (int tag : {29, 28, 27, 26, 31}) {
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (i == skip) continue;
                if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive)
                    continue;
                if (all[i].raw_tag != tag) continue;
                if (outdoor && !mv.walkable(all[i].fine_col, all[i].fine_row))
                    continue;
                return i;
            }
        }
    }
    return SIZE_MAX;
}

}  // namespace

GOC_TEST(violence_sabotage_damage_models) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = ents.all_mutable();

    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;

    // Pick a business master with a fat till; park the thug next door.
    goc::core::Cell* target = nullptr;
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.biz_till < 500) continue;
        target = &c;
        break;
    }
    EXPECT(target != nullptr);
    if (!target) return;
    auto& mv = w.movement();
    bool placed = false;
    for (int r = 1; r <= 4 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(target->fine_col + dx, target->fine_row + dy)) {
                    all[thug].fine_col =
                        static_cast<std::uint16_t>(target->fine_col + dx);
                    all[thug].fine_row =
                        static_cast<std::uint16_t>(target->fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);

    // RAID (regression): the haul is the retail loot ROLL off the
    // weekly profit (0x626620: profit·skill/126 + profit/2), funded by and
    // clamped to the till — NEVER the whole accumulated till. Stage a rich
    // old business (huge till) with a normal weekly profit: the loot must
    // stay profit-sized (the round-3 windfall was one raid banking a
    // five-figure lifetime till through the remit lane).
    target->biz_till = 50000;
    target->biz_profit = 300;
    const std::int32_t till0 = target->biz_till;
    const std::int32_t expected_loot =
        300 * static_cast<int>(all[thug].stealth) / 126 + 150;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Raid;
    o.dest_col = target->fine_col;
    o.dest_row = target->fine_row;
    w.orders().clear(thug);
    w.orders().assign(thug, o);
    // Re-pin: the Raid's end hands the loot to the crew
    // head's +0x180 box (0x495770, kind 21); fold it back onto the raider.
    const std::uint32_t h1 =
        goc::core::crew_head_of(all, static_cast<std::uint32_t>(thug) + 1);
    const std::int32_t box0 = h1 ? all[h1 - 1].team_box : 0;
    for (int t = 0; t < 600 && w.orders().queue(thug)->has_current(); ++t)
        w.debug_run_ticks(1);
    if (h1) {
        all[thug].till += all[h1 - 1].team_box - box0;
        all[h1 - 1].team_box = box0;
    }
    EXPECT(!w.orders().queue(thug)->has_current());
    std::printf("  raid loot=%d (expected %d) till %d -> %d\n",
                static_cast<int>(all[thug].till), expected_loot, till0,
                target->biz_till);
    EXPECT_EQ(static_cast<int>(all[thug].till), expected_loot);
    EXPECT_EQ(target->biz_till, till0 - expected_loot);
    EXPECT(all[thug].till < 1000);   // bounded: no lifetime-till windfall
    // No closure. 0x626620 sets the window bit (the week's money tick earns
    // nothing) and the exec drops the block's land value 16 (@0x4D2791).
    EXPECT_EQ(static_cast<int>(target->closed_weeks), 0);
    EXPECT((target->order_flags & 0x20) != 0);
    EXPECT(w.justice().crimes().size() >= 1u);   // raid filed

    // TORCH: re-pin - flags 0 (bit2 CLEAR) THROWS a MOLOTOV (kind
    // 0, @0x4D4229; the bit2 plant is kind 0 too, @0x4D3E09 push 0 - was the
    // incendiary kind 1, which belongs to SmashUp); its fire event (fire kind 2, power 10) leaves
    // the business in works state 2 with the burn-week formula and drops the
    // block LV by the section-1 fire reduction (stock 16).
    goc::core::Cell* t2 = nullptr;
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (&c == target || c.land_value < 32) continue;
        const int d = std::max(
            std::abs(static_cast<int>(c.fine_col) - all[thug].fine_col),
            std::abs(static_cast<int>(c.fine_row) - all[thug].fine_row));
        if (d > 12) continue;
        t2 = &c;
        break;
    }
    EXPECT(t2 != nullptr);
    if (!t2) return;
    const std::uint8_t lv0 = t2->land_value;
    goc::core::Order o2;
    o2.kind = goc::core::OrderKind::TorchBusiness;
    o2.dest_col = t2->fine_col;
    o2.dest_row = t2->fine_row;
    w.orders().clear(thug);
    w.orders().assign(thug, o2);
    bool saw_molotov = false, saw_incendiary = false;
    for (int t = 0; t < 3000 && w.orders().queue(thug)->has_current(); ++t) {
        w.debug_run_ticks(1);
        for (const auto& p : w.fire().projectiles()) {
            if (p.kind == 0 && p.sprite == 10) saw_molotov = true;
            if (p.kind == 1) saw_incendiary = true;
        }
    }
    EXPECT(!w.orders().queue(thug)->has_current());
    EXPECT(saw_molotov);       // Kind 0, model record 10
    EXPECT(!saw_incendiary);
    // Crime(28) files on the way out; the fuse may still be burning.
    for (int t = 0; t < 200 && t2->works_state == 0; ++t) w.debug_run_ticks(1);
    const int lvr_fire = w.econ_state()->land_value_reductions[0];
    EXPECT_EQ(static_cast<int>(t2->works_state), 2);   // molotov
    EXPECT(t2->works_weeks >= 1 && t2->works_weeks <= 10);
    // Re-pin: 0x627F90 never writes the +0x34 closure timer — the
    // repair runs on the works state alone (was: boarded, closed = weeks).
    EXPECT_EQ(static_cast<int>(t2->closed_weeks), 0);
    EXPECT_EQ(static_cast<int>(t2->land_value),
              static_cast<int>(lv0) - lvr_fire);
}

// Bomb phase machines (0x4D2950; re-pin - the arms were swapped):
// PLANT (bit2 SET) walks in, plants the resting 166-tick fuse projectile,
// leaves and waits out the fuse; THROW (bit2 CLEAR) pushes the Throw goal
// from the stand-off point - a FLYING kind-3 bomb (0x721AC0 targeted) - and
// completes at the release. Stock is
// consumed from the gang's +0x340 slot (kArmoryBomb, S28); an empty rack refuses with -6.
GOC_TEST(violence_bomb_phase_machines) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = ents.all_mutable();

    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    EXPECT(g >= 0);

    goc::core::Cell* target = nullptr;
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.works_weeks > 0) continue;
        target = &c;
        break;
    }
    EXPECT(target != nullptr);
    if (!target) return;
    auto& mv = w.movement();
    bool placed = false;
    for (int r = 1; r <= 4 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(target->fine_col + dx, target->fine_row + dy)) {
                    all[thug].fine_col =
                        static_cast<std::uint16_t>(target->fine_col + dx);
                    all[thug].fine_row =
                        static_cast<std::uint16_t>(target->fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);

    // No bombs in the rack: the exec refuses with NotEnoughBombs (-6).
    // (Zero the slot first — the authored sections 6-9 budget dwords now
    // stock the load-time armories, so gangs may START with bombs.)
    // S28 (main's approval): the bomb stock is the +0x340 word, kArmoryBomb (0x4D2950 @0x4D2CE1;
    // the -6 bump 0x6D4690 L669-L670); slot 4 was the recode's, which no retail word fills.
    const_cast<std::int32_t*>(w.armory(static_cast<std::size_t>(g)))[goc::core::World::kArmoryBomb] = 0;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::BombBusiness;
    o.dest_col = target->fine_col;
    o.dest_row = target->fine_row;
    w.orders().clear_feedback();
    w.orders().clear(thug);
    w.orders().assign(thug, o);
    for (int t = 0; t < 100 && w.orders().queue(thug)->has_current(); ++t)
        w.debug_run_ticks(1);
    EXPECT(!w.orders().queue(thug)->has_current());
    bool refused = false;
    for (const auto& fb : w.orders().feedback())
        if (fb.kind == goc::core::OrderKind::BombBusiness &&
            fb.reason == goc::core::kRefusalNotEnoughBombs)
            refused = true;
    EXPECT(refused);

    // Stock a bomb and PLANT: the projectile appears with the 166-tick
    // fuse; the planter walks clear and waits it out; the blast leaves the
    // business blazing (state 3).
    // S28 (main's approval): the bomb stock is the +0x340 word, kArmoryBomb (0x4D2950 @0x4D2CE1;
    // the -6 bump 0x6D4690 L669-L670); slot 4 was the recode's, which no retail word fills.
    const_cast<std::int32_t*>(w.armory(static_cast<std::size_t>(g)))[goc::core::World::kArmoryBomb] = 2;
    o.flags = goc::core::kOrderAreaSmall;   // bit2 SET = plant
    w.orders().clear(thug);
    w.orders().assign(thug, o);
    bool saw_fuse = false;
    int t = 0;
    for (; t < 4000 && w.orders().queue(thug)->has_current(); ++t) {
        w.debug_run_ticks(1);
        for (const auto& p : w.fire().projectiles())
            if (p.kind == 3 && p.col == target->fine_col &&
                p.row == target->fine_row)
                saw_fuse = true;
    }
    EXPECT(!w.orders().queue(thug)->has_current());
    EXPECT(saw_fuse);
    // S28 (main's approval): the bomb stock is the +0x340 word, kArmoryBomb (0x4D2950 @0x4D2CE1;
    // the -6 bump 0x6D4690 L669-L670); slot 4 was the recode's, which no retail word fills.
    EXPECT_EQ(w.armory(static_cast<std::size_t>(g))[goc::core::World::kArmoryBomb], 1);   // stock consumed
    for (int k = 0; k < 200 && target->works_state == 0; ++k)
        w.debug_run_ticks(1);
    EXPECT_EQ(static_cast<int>(target->works_state), 3);      // blazing
    EXPECT(target->fire_flags & 1);
    EXPECT(w.justice().crimes().size() >= 1u);                // crime(25)
    // Round-8 soak obs-1b: the leave leg must clear the struck cell before
    // the 166-tick fuse — the planter SURVIVES his own blast (the blast
    // kill zone is the bomb cell's occupants, 0x524820).
    EXPECT(all[thug].alive);
    EXPECT(all[thug].fine_col != target->fine_col ||
           all[thug].fine_row != target->fine_row);
    std::printf("  plant: %d ticks, weeks=%d pool=%u\n", t, target->works_weeks,
                target->works_pool);

    // THROW machine (bit2 CLEAR): completes right after the release.
    goc::core::Cell* t2 = nullptr;
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.works_weeks > 0 || &c == target) continue;
        t2 = &c;
        break;
    }
    EXPECT(t2 != nullptr);
    if (!t2) return;
    placed = false;
    for (int r = 2; r <= 4 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(t2->fine_col + dx, t2->fine_row + dy)) {
                    all[thug].fine_col =
                        static_cast<std::uint16_t>(t2->fine_col + dx);
                    all[thug].fine_row =
                        static_cast<std::uint16_t>(t2->fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);
    goc::core::Order o2;
    o2.kind = goc::core::OrderKind::BombBusiness;
    o2.dest_col = t2->fine_col;   // flags 0: bit2 CLEAR = throw
    o2.dest_row = t2->fine_row;
    w.orders().clear(thug);
    w.orders().assign(thug, o2);
    int t3 = 0;
    int released = -1;   // the tick the Throw goal let the bomb fly
    bool saw_flight = false;
    for (; t3 < 600 && w.orders().queue(thug)->has_current(); ++t3) {
        w.debug_run_ticks(1);
        if (released < 0)
            for (const auto& p : w.fire().projectiles())
                if (p.kind == 3 && p.armed && (p.vel_x != 0 || p.vel_y != 0)) released = t3;
    }
    for (const auto& p : w.fire().projectiles())   // released this tick
        if (p.kind == 3 && p.armed && (p.vel_x != 0 || p.vel_y != 0))
            saw_flight = true;
    EXPECT(!w.orders().queue(thug)->has_current());
    // DOOR-ANCHOR-B (main's approval 2026-11-19): the throw arm walks before it
    // throws. 0x4D2950 L352-L354 converts the dest with 0x402333 = 0x60B5C0, which leaves this
    // interior dest as it is, so 0x4C5810 walks to the building and 0x564060's arm ends the walk
    // at its door point (69,7); phase 1 then faces and throws. The thrower does NOT wait out
    // the fuse: the order ends within a few ticks of the release (it used to be timed from the
    // order, t3 < 200, sized for the old stand-off throw).
    std::printf("  throw: released at %d, order ended at %d, thrower (%u,%u) site (%u,%u)\n",
                released, t3, all[thug].fine_col, all[thug].fine_row, t2->fine_col,
                t2->fine_row);
    EXPECT(released >= 0);
    EXPECT(t3 - released <= 4);
    EXPECT(mv.walkable(all[thug].fine_col, all[thug].fine_row));   // at the door point
    EXPECT_EQ(static_cast<int>(all[thug].fine_col), 69);
    EXPECT_EQ(static_cast<int>(all[thug].fine_row), 7);
    EXPECT(saw_flight);   // The Throw goal flies the bomb
    // S28 (main's approval): the bomb stock is the +0x340 word, kArmoryBomb (0x4D2950 @0x4D2CE1;
    // the -6 bump 0x6D4690 L669-L670); slot 4 was the recode's, which no retail word fills.
    EXPECT_EQ(w.armory(static_cast<std::size_t>(g))[goc::core::World::kArmoryBomb], 0);
    for (int k = 0; k < 250 && t2->works_state == 0; ++k) w.debug_run_ticks(1);
    EXPECT_EQ(static_cast<int>(t2->works_state), 3);
}

// Kidnap phase machine (0x4D45B0, settled model): approach -> grab
// (escort-controller + the city abduction list) -> walk home -> CUSTODY
// REGISTRATION at the hideout (the retail ph6/7 gang+0x17C prisoner
// record) — the ORDER COMPLETES there and the captive stays held until
// the prisoner-choice layer resolves it (no tick timer exists in retail;
// the staged 800-tick hold is retired). The Order.money stand-in books at
// custody; a Release choice then frees the captive at the rollover.
GOC_TEST(violence_kidnap_phase_machine) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = ents.all_mutable();

    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;

    // Victim: a rival hood (gang target -> the ransom transfer runs), but
    // civilian-seizable behaviour keeps the grab deterministic: use a
    // civilian and assign them a rival gang for the payoff.
    std::size_t vict = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].raw_tag == 16) { vict = i; break; }
    EXPECT(vict != SIZE_MAX);
    if (vict == SIZE_MAX) return;
    const int vg = (all[thug].gang + 1) % 4;
    all[vict].gang = vg;
    auto& mv = w.movement();
    bool placed = false;
    for (int r = 1; r <= 4 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(all[thug].fine_col + dx,
                                all[thug].fine_row + dy)) {
                    all[vict].fine_col =
                        static_cast<std::uint16_t>(all[thug].fine_col + dx);
                    all[vict].fine_row =
                        static_cast<std::uint16_t>(all[thug].fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);

    const std::int64_t vcash0 = w.gangs()[static_cast<std::size_t>(vg)].cash;
    const std::int64_t mcash0 =
        w.gangs()[static_cast<std::size_t>(all[thug].gang)].cash;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Kidnap;
    o.target_index1 = static_cast<std::uint32_t>(vict) + 1;
    o.money = 500;   // ransom demand
    w.orders().clear(thug);
    w.orders().assign(thug, o);

    bool grabbed = false, listed = false;
    int t = 0;
    for (; t < 6000 && w.orders().queue(thug)->has_current(); ++t) {
        w.debug_run_ticks(1);
        if (all[vict].arrested) grabbed = true;
        if (!w.orders().abductions().empty()) listed = true;
    }
    EXPECT(!w.orders().queue(thug)->has_current());
    EXPECT(grabbed);   // the escort-controller seized the victim
    EXPECT(listed);    // the city abduction list carried the record
    // The order completed AT custody registration — the captive is
    // STILL HELD (the retail prisoner record), not released by a timer.
    EXPECT_EQ(w.orders().abductions().size(), 1u);
    EXPECT(w.orders().abductions()[0].held);
    EXPECT(all[vict].arrested);
    // Ransom stand-in moved victim-gang treasury -> captor gang at custody.
    EXPECT_EQ(w.gangs()[static_cast<std::size_t>(vg)].cash, vcash0 - 500);
    EXPECT_EQ(w.gangs()[static_cast<std::size_t>(all[thug].gang)].cash,
              mcash0 + 500);
    // Kidnapping drew a case.
    EXPECT(w.justice().crimes().size() >= 1u);
    // Custody survives the captor taking NEW orders (the retail order is
    // complete; the prisoner rides the gang book, not the order slot).
    goc::core::Order g2;
    g2.kind = goc::core::OrderKind::GoTo;
    g2.dest_col = all[thug].fine_col;
    g2.dest_row = all[thug].fine_row;
    w.orders().assign(thug, g2);
    w.debug_run_ticks(4);
    EXPECT_EQ(w.orders().abductions().size(), 1u);
    EXPECT(all[vict].arrested);
    // The prisoner-choice layer resolves it: Release frees at once (0x4A7CD0);
    // the closed record goes at the rollover.
    const int bg = all[thug].gang;
    EXPECT(w.set_prisoner_action(0, 4 /*kPrisonerRelease*/,
                                 static_cast<std::size_t>(bg)));
    w.debug_run_weekly_knowledge();   // the prisoner pass
    EXPECT(w.orders().abductions().empty());
    EXPECT(!all[vict].arrested);
    std::printf("  kidnap custody registered in %d ticks; ransom 500 booked; "
                "release freed the captive\n", t);
}

// F4 (soak leg4d2..d7): an INTERIOR target no longer wedges the
// grab phase in endless retry. Retail ph1: interior
// test 0x403F44 -> bark, Stop(160), RE-ROUTE THE INTERIOR LEG (0x407068
// direct), clear phase -> retry — the kidnapper walks INSIDE and grabs at
// the target's interior position. The recode used to re-arm the 160-tick
// wait forever without the leg; HQ-holed targets made live custody
// unreachable. This pins the fixed machine end-to-end: doorstep stop ->
// interior entry -> seize -> step-out -> return leg -> custody
// registration (the order completes there; the captive stays).
GOC_TEST(violence_kidnap_interior_target_resolves) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = ents.all_mutable();

    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;

    // Victim: a civilian moved INSIDE a building (an unwalkable interior
    // cell near the thug), rival-ganged for the ransom transfer. The
    // civilian OnSeized outcome (follow) keeps the grab itself
    // deterministic — the interior routing is what this test pins.
    std::size_t vict = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].raw_tag == 16) { vict = i; break; }
    EXPECT(vict != SIZE_MAX);
    if (vict == SIZE_MAX) return;
    const int vg = (all[thug].gang + 1) % 4;
    all[vict].gang = vg;
    auto& mv = w.movement();
    bool placed = false;
    for (int r = 1; r <= 6 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                const int c = all[thug].fine_col + dx;
                const int rr = all[thug].fine_row + dy;
                if (c < 1 || rr < 1) continue;
                if (mv.walkable(c, rr)) continue;   // want an INTERIOR cell
                // ...that has a walkable doorstep ring, so the approach and
                // the step-out both have somewhere to land.
                bool ring = false;
                for (int ry = -1; ry <= 1 && !ring; ++ry)
                    for (int rx = -1; rx <= 1 && !ring; ++rx)
                        if (mv.walkable(c + rx, rr + ry)) ring = true;
                if (!ring) continue;
                all[vict].fine_col = static_cast<std::uint16_t>(c);
                all[vict].fine_row = static_cast<std::uint16_t>(rr);
                placed = true;
            }
    EXPECT(placed);
    if (!placed) return;
    EXPECT(!mv.walkable(all[vict].fine_col, all[vict].fine_row));

    const std::int64_t vcash0 = w.gangs()[static_cast<std::size_t>(vg)].cash;
    const std::int64_t mcash0 =
        w.gangs()[static_cast<std::size_t>(all[thug].gang)].cash;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Kidnap;
    o.target_index1 = static_cast<std::uint32_t>(vict) + 1;
    o.money = 750;
    w.orders().clear(thug);
    w.orders().assign(thug, o);

    bool grabbed = false, listed = false;
    int t = 0;
    for (; t < 8000 && w.orders().queue(thug)->has_current(); ++t) {
        w.debug_run_ticks(1);
        if (all[vict].arrested) grabbed = true;
        if (!w.orders().abductions().empty()) listed = true;
    }
    // The pre-fix machine never left ph1 (endless 160-tick retry): the
    // order would still be current at any horizon and no grab would land.
    EXPECT(!w.orders().queue(thug)->has_current());
    EXPECT(grabbed);
    EXPECT(listed);
    // Custody registered — captive held past order completion.
    EXPECT_EQ(w.orders().abductions().size(), 1u);
    EXPECT(w.orders().abductions()[0].held);
    EXPECT(all[vict].arrested);
    EXPECT_EQ(w.gangs()[static_cast<std::size_t>(vg)].cash, vcash0 - 750);
    EXPECT_EQ(w.gangs()[static_cast<std::size_t>(all[thug].gang)].cash,
              mcash0 + 750);
    std::printf("  interior kidnap registered custody in %d ticks "
                "(captive held + ransom booked)\n", t);
}

GOC_TEST(violence_intimidate_and_guard) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = ents.all_mutable();

    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    EXPECT(g >= 0);

    // Victim: a civilian standing outdoors near the thug (teleport one in).
    std::size_t vict = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive)
            continue;
        if (all[i].raw_tag != 16) continue;
        vict = i;
        break;
    }
    EXPECT(vict != SIZE_MAX);
    if (vict == SIZE_MAX) return;
    auto& mv = w.movement();
    bool placed = false;
    for (int r = 1; r <= 4 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(all[thug].fine_col + dx,
                                all[thug].fine_row + dy)) {
                    all[vict].fine_col =
                        static_cast<std::uint16_t>(all[thug].fine_col + dx);
                    all[vict].fine_row =
                        static_cast<std::uint16_t>(all[thug].fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);

    const goc::core::Cell* vc = w.grid()->at(all[vict].fine_col,
                                             all[vict].fine_row);
    // Intimidate a civilian: the order completes and nobody is hurt.
    // retail books the civilian's OWN +10 fear (0x4DE030 case 16) - persons
    // carry no attitude bytes in the recode, so nothing lands on the cell
    // (the old port's cell fear +32 / hostility -16 is gone; the class
    // table is pinned by violence_intimidate_roll_and_outcomes_ord6).
    goc::core::Order o;
    o.kind = goc::core::OrderKind::IntimidatePerson;
    o.target_index1 = static_cast<std::uint32_t>(vict) + 1;
    w.orders().clear(thug);
    w.orders().assign(thug, o);
    all[thug].intimidation = 255;   // make the swing land fast
    for (int t = 0; t < 2000 && w.orders().queue(thug)->has_current(); ++t)
        w.debug_run_ticks(1);
    EXPECT(!w.orders().queue(thug)->has_current());
    vc = w.grid()->at(all[vict].fine_col, all[vict].fine_row);
    if (vc && g >= 0 && g < 4) {
        // Informational: the victim's cell channel (untouched since).
        std::printf("  fear[g]=%d at victim cell after intimidation\n",
                    vc->occ_fear[g]);
    }
    EXPECT(all[vict].alive);   // intimidation is non-lethal

    // Guard: the executor holds the post and looks at nobody (0x4CBD00). Who a
    // posted man fires on is the street look's keep test (0x6F76B0), pinned by
    // ai12_threat_filter_by_stance and ai12_acquire_target_picks_kept_rival; the
    // order pump alone (debug_run_ticks) fires on no one, at War as at Peace.
    // The old executor shot the nearest man of any other gang.
    const std::size_t foe = find_gangster(w, thug);
    EXPECT(foe != SIZE_MAX);
    if (foe == SIZE_MAX) return;
    // (fixture fix, main's approval): since S24-S27 put Scene1's free men on
    // the street, find_gangster can return a free tag-29 hood (gang -1). The stance
    // writes below then indexed gangs[tg].stance[SIZE_MAX] and gangs[SIZE_MAX] - a
    // heap write before the gangs vector on every run, which segfaulted only when the
    // heap layout made it (S28's intermittent crash; the Debug CRT asserts on it
    // every run). The foe is a man of another gang, as this block reads.
    if (all[foe].gang < 0 || all[foe].gang > 3 || all[foe].gang == all[thug].gang)
        all[foe].gang = (all[thug].gang + 1) % 4;
    EXPECT(all[foe].gang >= 0 && all[foe].gang < 4 && all[foe].gang != all[thug].gang);
    all[foe].fine_col = all[thug].fine_col;
    all[foe].fine_row =
        static_cast<std::uint16_t>(all[thug].fine_row + 2);
    all[thug].firearms = 255;
    all[thug].weapon = 9;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    const auto tg = static_cast<std::size_t>(all[thug].gang);
    const auto fg = static_cast<std::size_t>(all[foe].gang);
    goc::core::Order og;
    og.kind = goc::core::OrderKind::GuardPosition;
    og.dest_col = all[thug].fine_col;
    og.dest_row = all[thug].fine_row;
    w.orders().clear(thug);
    w.orders().assign(thug, og);
    w.orders().clear(foe);   // he stands where he was put
    for (std::uint8_t st : {goc::core::kStancePeace, goc::core::kStanceWar}) {
        gangs[tg].stance[fg] = st;
        gangs[fg].stance[tg] = st;
        for (int t = 0; t < 600; ++t) w.debug_run_ticks(1);
        EXPECT(all[foe].alive);
        EXPECT(all[thug].alive);
    }
    // Guard posts hold.
    EXPECT(w.orders().queue(thug)->has_current());
}

// AssaultPerson NEVER kills. Retail 0x4D6060 has no death
// call (ph5 = the 0x4DE430(100) cascade + gang hostility +16, then done)
// and the close-combat blow 0x465C20 only lowers stamina. The retired W19-2
// wound accumulator (Slot::cc_wounds >= 3) was never reset, so with the
// Cart table bound every landed assault from a hood's THIRD on killed —
// this drives one hood through six landed beatings (four victims, two of
// them assaulted twice) with Cart.xtx bound and requires every victim to
// walk away.
GOC_TEST(violence_assault_never_kills_ord3) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    const auto cart = goc::data::CartTable::load(
        (fs::path(GOC_GAME_ROOT) / "Data" / "Cart.xtx").string());
    EXPECT(cart.has_value());
    if (!cart) return;
    w.set_cart_table(&*cart);   // the pre-fix lethal configuration
    auto& all =
        const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& mv = w.movement();

    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    all[thug].intimidation = 255;   // land the swing fast

    std::vector<std::size_t> victims;
    for (std::size_t i = 0; i < all.size() && victims.size() < 4; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 16)
            victims.push_back(i);
    EXPECT_EQ(victims.size(), 4u);
    if (victims.size() < 4) return;

    const auto park_beside_thug = [&](std::size_t v) {
        for (int r = 1; r <= 4; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (mv.walkable(all[thug].fine_col + dx,
                                    all[thug].fine_row + dy)) {
                        all[v].fine_col = static_cast<std::uint16_t>(
                            all[thug].fine_col + dx);
                        all[v].fine_row = static_cast<std::uint16_t>(
                            all[thug].fine_row + dy);
                        return true;
                    }
                }
        return false;
    };

    // Six beatings: v0, v1, v0 (repeat), v2, v3, v1 (repeat).
    const std::size_t plan[6] = {victims[0], victims[1], victims[0],
                                 victims[2], victims[3], victims[1]};
    int landed = 0;
    for (const std::size_t v : plan) {
        EXPECT(park_beside_thug(v));
        goc::core::Order o;
        o.kind = goc::core::OrderKind::AssaultPerson;
        o.target_index1 = static_cast<std::uint32_t>(v) + 1;
        o.target_id = all[v].id;
        w.orders().clear(thug);
        w.orders().assign(thug, o);
        int t = 0;
        // S32: 6,000 ticks (Person_Tick 0x4C3DD0 runs on the heavy tick only; a victim who
        // wanders off took 4,100).
        for (; t < 6000 && w.orders().queue(thug)->has_current(); ++t)
            w.debug_run_ticks(1);
        // The order completes only on a landed beating (or a lost target);
        // the victim stayed on the map, so completion == landed.
        if (!w.orders().queue(thug)->has_current() && all[v].on_map())
            ++landed;
        EXPECT(all[v].alive);   // The beating never kills
    }
    std::printf("  %d/6 landed beatings, all victims alive\n", landed);
    EXPECT_EQ(landed, 6);
    for (const std::size_t v : victims) EXPECT(all[v].alive);
}

// A kill order on a target holed up INSIDE a building resolves
// through the enter-building ambush machine (0x665A90)
// instead of silently completing at the door — the recode gap (7.20) that
// fizzled every AI Attack-GL boss kill. Someone dies: either
// the intruder falls to a defender roll, or the strike lands on the
// target. Either way the order COMPLETES and the kill telemetry moves.
// The test now reads "a hunter who may walk in resolves
// through the machine". Retail's pursuit goal 0x5DE990 (L121-L216) takes a
// hunter straight to an indoor gang man's cell only in the cases of
// the victim here is put in case (v), seen by the killer's gang
// (person +0x5C + gang non-zero, L121-L149). The unseen case, where the order
// ends at the door with the failed message and nobody dies, is pinned by
// s11_kill_needs_a_lead_for_an_unseen_gang_man_indoors (test_lane_s10.cpp).
GOC_TEST(violence_indoor_kill_enter_building_resolves) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());

    const std::size_t killer = find_gangster(w);
    EXPECT(killer != SIZE_MAX);
    if (killer == SIZE_MAX) return;
    const int kg = all[killer].gang;
    EXPECT(kg >= 0);

    // Victim: a rival gang hood PLACED INSIDE a business master (an
    // unwalkable interior cell) near a walkable doorstep.
    auto& mv = w.movement();
    goc::core::Cell* house = nullptr;
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (mv.walkable(c.fine_col, c.fine_row)) continue;   // interior only
        bool doorstep = false;
        for (int dy = -2; dy <= 2 && !doorstep; ++dy)
            for (int dx = -2; dx <= 2 && !doorstep; ++dx)
                if (mv.walkable(c.fine_col + dx, c.fine_row + dy))
                    doorstep = true;
        if (doorstep) { house = &c; break; }
    }
    EXPECT(house != nullptr);
    if (!house) return;

    std::size_t vict = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (i == killer) continue;
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.raw_tag != 29 && e.raw_tag != 28) continue;
        if (e.gang < 0 || e.gang == kg) continue;
        vict = i;
        break;
    }
    EXPECT(vict != SIZE_MAX);
    if (vict == SIZE_MAX) return;
    all[vict].fine_col = house->fine_col;
    all[vict].fine_row = house->fine_row;
    w.orders().clear(vict);
    // The victim's gang is at War with the killer's: the occupant defends
    // (join threshold 0 at War — the defender roll gets its shot).
    if (kg < 4 && all[vict].gang < 4)
        gangs[static_cast<std::size_t>(all[vict].gang)]
            .stance[static_cast<std::size_t>(kg)] = goc::core::kStanceWar;
    // Park the killer on the doorstep ring.
    bool placed = false;
    for (int r = 1; r <= 3 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(house->fine_col + dx, house->fine_row + dy)) {
                    all[killer].fine_col =
                        static_cast<std::uint16_t>(house->fine_col + dx);
                    all[killer].fine_row =
                        static_cast<std::uint16_t>(house->fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);

    const long long kills0 = w.telemetry().kills;
    // KILL-CREDIT (the user's ruling 2026-11-27.1): the
    // HoF kill counters (gang+1232) hold the authored base - retail's +0x4D0
    // has no in-play writer, so the kill credits no gang.
    long long hof0 = 0;
    for (std::size_t g = 0; g < 4; ++g) hof0 += w.hof_kills(g);
    // Re-pin: the killer carries a pistol (+0xC4 = 9) — an unarmed
    // Kill becomes an Assault (0x4D6E40 ph0).
    all[killer].weapon = 9;
    // One of the killer's gang has just seen the victim.
    if (kg >= 0 && kg < 4)
        all[vict].seen_cooldown[static_cast<std::size_t>(kg)] = 166;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(vict) + 1;
    o.target_id = all[vict].id;
    w.orders().clear(killer);
    w.orders().assign(killer, o);
    int t = 0;
    for (; t < 3000 && w.orders().queue(killer)->has_current(); ++t)
        w.debug_run_ticks(1);
    const bool victim_dead = !all[vict].alive;
    const bool killer_dead = !all[killer].alive;
    long long hof1 = 0;
    for (std::size_t g = 0; g < 4; ++g) hof1 += w.hof_kills(g);
    std::printf("  resolved after %d ticks: victim_dead=%d killer_dead=%d "
                "kills %lld -> %lld (hof %lld -> %lld)\n",
                t, victim_dead ? 1 : 0, killer_dead ? 1 : 0, kills0,
                w.telemetry().kills, hof0, hof1);
    EXPECT(!w.orders().queue(killer)->has_current());   // no door stall
    EXPECT(victim_dead || killer_dead);                 // blood either way
    EXPECT(w.telemetry().kills > kills0);
    EXPECT_EQ(hof1, hof0);   // KILL-CREDIT: no gang is credited (.1)
}

// The 0x665A90 entry-fight roll, re-read against the disassembly —
// `atk > rand % max(1, def*E/100 + atk)` with atk = the INTRUDER's +0xB3
// firearms (the old port used the defender's skill on both sides, so a
// defender won ~1/(1+E/100) whatever the skills), E = 105 for a business
// (115/125 only on a kind-2 premises) minus (stealth - 32), and only
// gangsters 28/29/31 (+ hires) defend. Three legs, each made deterministic
// by the operands themselves (one RNG draw whose result cannot matter):
//  (a) an unarmed intruder (atk 0): `0 > x` never holds -> he falls to a
//      1-firearms defender (old port: a coin flip);
//  (b) a 255-stealth gunman: E = 105 - 223 < 0 drives the denominator to
//      the floor 1 -> the roll is 0 and every defender falls even at
//      firearms 255 (old port: ~47% the intruder died);
//  (c) a rival ACCOUNTANT (tag 26) never defends (0x665A90 collects only
//      0x1C/0x1D/0x1F): the unarmed intruder walks in and the strike lands
//      (old port: tag 26 defended with its firearms).
GOC_TEST(violence_enter_building_ambush_roll_ord5) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    struct Leg {
        const char* name;
        int victim_tag;     // re-tag the rival victim (0 = keep 29)
        int def_firearms;
        int atk_firearms;
        int atk_stealth;
        bool expect_killer_alive;
        bool expect_victim_alive;
    };
    const Leg legs[3] = {
        {"unarmed intruder", 0, 1, 0, 0, false, true},
        {"stealth gunman", 0, 255, 255, 255, true, false},
        {"accountant never defends", 26, 255, 0, 0, true, false},
    };
    for (const Leg& leg : legs) {
        auto ctx = scene1();
        EXPECT(ctx != nullptr);
        if (!ctx) return;
        auto& w = ctx->w;
        auto& all = const_cast<goc::core::EntityStore&>(w.entities())
                        .all_mutable();
        auto& gangs =
            const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
        auto& mv = w.movement();
        auto* grid = const_cast<goc::core::CityGrid*>(w.grid());

        const std::size_t killer = find_gangster(w);
        EXPECT(killer != SIZE_MAX);
        if (killer == SIZE_MAX) return;
        const int kg = all[killer].gang;

        // A plain business master (no premises: E = 105, one position)
        // with an unwalkable interior next to a walkable doorstep.
        goc::core::Cell* house = nullptr;
        for (auto& c : grid->cells_mutable()) {
            if (!c.is_business() || c.biz_kind == 0x80 || c.premises) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (mv.walkable(c.fine_col, c.fine_row)) continue;
            bool doorstep = false;
            for (int dy = -2; dy <= 2 && !doorstep; ++dy)
                for (int dx = -2; dx <= 2 && !doorstep; ++dx)
                    if (mv.walkable(c.fine_col + dx, c.fine_row + dy))
                        doorstep = true;
            if (doorstep) { house = &c; break; }
        }
        EXPECT(house != nullptr);
        if (!house) return;
        const auto in_house = [&](const goc::core::Entity& p) {
            const goc::core::Cell* c = grid->at(p.fine_col, p.fine_row);
            if (!c) return false;
            if (c == house) return true;
            return c->master_col == house->fine_col &&
                   c->master_row == house->fine_row;
        };

        std::size_t vict = SIZE_MAX;
        for (std::size_t i = 0; i < all.size() && vict == SIZE_MAX; ++i) {
            const auto& p = all[i];
            if (i == killer || p.kind != goc::core::EntityKind::Person ||
                !p.alive || !p.on_map())
                continue;
            if (p.raw_tag == 29 && p.gang >= 0 && p.gang != kg) vict = i;
        }
        EXPECT(vict != SIZE_MAX);
        if (vict == SIZE_MAX) return;
        if (leg.victim_tag != 0)
            all[vict].raw_tag = static_cast<std::uint8_t>(leg.victim_tag);
        all[vict].fine_col = house->fine_col;
        all[vict].fine_row = house->fine_row;
        all[vict].firearms = static_cast<std::uint8_t>(leg.def_firearms);
        w.orders().clear(vict);
        if (kg < 4 && all[vict].gang < 4)
            gangs[static_cast<std::size_t>(all[vict].gang)]
                .stance[static_cast<std::size_t>(kg)] =
                goc::core::kStanceWar;
        // Nobody else inside: the victim is the only possible defender.
        for (std::size_t i = 0; i < all.size(); ++i)
            if (i != vict && i != killer && all[i].on_map() &&
                all[i].kind == goc::core::EntityKind::Person &&
                in_house(all[i]))
                all[i].custody = true;
        bool placed = false;
        for (int r = 1; r <= 3 && !placed; ++r)
            for (int dy = -r; dy <= r && !placed; ++dy)
                for (int dx = -r; dx <= r && !placed; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (mv.walkable(house->fine_col + dx,
                                    house->fine_row + dy)) {
                        all[killer].fine_col = static_cast<std::uint16_t>(
                            house->fine_col + dx);
                        all[killer].fine_row = static_cast<std::uint16_t>(
                            house->fine_row + dy);
                        placed = true;
                    }
                }
        EXPECT(placed);
        all[killer].firearms = static_cast<std::uint8_t>(leg.atk_firearms);
        all[killer].stealth = static_cast<std::uint8_t>(leg.atk_stealth);
        all[killer].weapon = 9;   // Re-pin: armed (0x4D6E40 ph0)
        // One of the killer's gang has just seen the victim
        // (person +0x5C + gang), so the Kill walks in (case
        // (v)). Unseen, a gang's man indoors is not found and the order ends at
        // the door; this test is about the roll once the hunter is in.
        if (kg >= 0 && kg < 4)
            all[vict].seen_cooldown[static_cast<std::size_t>(kg)] = 166;

        goc::core::Order o;
        o.kind = goc::core::OrderKind::KillPerson;
        o.target_index1 = static_cast<std::uint32_t>(vict) + 1;
        o.target_id = all[vict].id;
        w.orders().clear(killer);
        w.orders().assign(killer, o);
        int t = 0;
        for (; t < 3000 && w.orders().queue(killer)->has_current(); ++t)
            w.debug_run_ticks(1);
        std::printf("  %s: resolved after %d ticks, killer_alive=%d "
                    "victim_alive=%d\n",
                    leg.name, t, all[killer].alive ? 1 : 0,
                    all[vict].alive ? 1 : 0);
        EXPECT(!w.orders().queue(killer)->has_current());
        EXPECT_EQ(all[killer].alive, leg.expect_killer_alive);
        EXPECT_EQ(all[vict].alive, leg.expect_victim_alive);
    }
}

// The retail DIRECT gang-book bumps per incident (0x40524A -> 0x6DF6E0
// add-then-floor-106) are posted by the EXECUTORS on
// the struck cell OCCUPIER's gang — a tag-28 front's gang or the tag-30
// gang host — never for a civilian keeper: smash +33 (0x4D3290), bomb +100
// and torch +66 on type-3/9 struck cells (0x4D2950 / 0x4D3AB0), raid +12
// on a front's gang but a RAW +16 (gang vt+0x6C = 0x5A2B10, no floor) on a
// tag-30 host (0x4D2250), assault +16 on a beaten gang rank (0x4D6060
// ph5), the kidnap debrief +16 (0x4D7AA0) and the prisoner record's weekly
// +16 for its first four weeks (0x4A79C0). The old port posted direct = 0
// (window-only) at every asset site and nothing at the rest.
GOC_TEST(violence_ai8_direct_hostility_per_incident) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all =
        const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    auto& mv = w.movement();

    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int pg = all[thug].gang;
    int vg = -1;
    for (int g = 0; g < 4 && vg < 0; ++g)
        if (g != pg && static_cast<std::size_t>(g) < gangs.size() &&
            gangs[static_cast<std::size_t>(g)].active)
            vg = g;
    EXPECT(pg >= 0 && vg >= 0);
    if (pg < 0 || vg < 0) return;
    const auto V = static_cast<std::size_t>(vg);
    const auto P = static_cast<std::size_t>(pg);
    std::size_t front = SIZE_MAX;   // a live gang-V member to run cell B
    for (std::size_t i = 0; i < all.size() && front == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == vg && all[i].raw_tag == 29)
            front = i;
    EXPECT(front != SIZE_MAX);
    if (front == SIZE_MAX) return;

    // Three civilian type-3/9 business masters near each other: A becomes a
    // runner-less gang-V cell (tag-30 host), B a gang-V cell with a live
    // stationed front (tag 28), C stays a civilian keeper's shop.
    std::vector<goc::core::Cell*> biz;
    for (auto& c : grid.cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.premises) continue;
        if (c.type != 3 && c.type != 9) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.works_weeks > 0) continue;
        if (!biz.empty() &&
            std::max(std::abs(static_cast<int>(c.fine_col) - biz[0]->fine_col),
                     std::abs(static_cast<int>(c.fine_row) - biz[0]->fine_row)) >
                15)
            continue;
        biz.push_back(&c);
        if (biz.size() == 3) break;
    }
    EXPECT_EQ(biz.size(), 3u);
    if (biz.size() < 3) return;
    goc::core::Cell& A = *biz[0];
    goc::core::Cell& B = *biz[1];
    goc::core::Cell& C = *biz[2];
    A.runner_gang = static_cast<std::int8_t>(vg);
    A.runner_entity = 0;
    B.runner_gang = static_cast<std::int8_t>(vg);
    B.runner_entity = static_cast<std::uint32_t>(front) + 1;
    C.occupied = 1;
    C.racket_gang = static_cast<std::int8_t>(vg);   // racketed, not gang-run
    // S28 (main's approval): the bomb stock is the +0x340 word, kArmoryBomb (0x4D2950 @0x4D2CE1;
    // the -6 bump 0x6D4690 L669-L670); slot 4 was the recode's, which no retail word fills.
    const_cast<std::int32_t*>(w.armory(P))[goc::core::World::kArmoryBomb] = 4;  // bombs for the throws

    const auto park_near = [&](const goc::core::Cell& t, int rmin) {
        for (int r = rmin; r <= rmin + 3; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (mv.walkable(t.fine_col + dx, t.fine_row + dy)) {
                        all[thug].fine_col =
                            static_cast<std::uint16_t>(t.fine_col + dx);
                        all[thug].fine_row =
                            static_cast<std::uint16_t>(t.fine_row + dy);
                        return true;
                    }
                }
        return false;
    };
    // Run one business order on `t` with the victim book staged at `h0`;
    // returns gang V's book toward the perp right after completion (bombs
    // are THROWN — the order ends before the fuse, so no blast kill can
    // post its own +33 into the read).
    const auto run_on = [&](goc::core::OrderKind k, goc::core::Cell& t,
                            int h0) {
        gangs[V].hostility[P] = static_cast<std::uint8_t>(h0);
        EXPECT(park_near(t, k == goc::core::OrderKind::BombBusiness ? 2 : 1));
        goc::core::Order o;
        o.kind = k;
        o.dest_col = t.fine_col;
        o.dest_row = t.fine_row;
        // Flags 0 (bit2 CLEAR) = the bomb's throw from outside.
        w.orders().clear(thug);
        w.orders().assign(thug, o);
        for (int i = 0; i < 4000 && w.orders().queue(thug)->has_current(); ++i)
            w.debug_run_ticks(1);
        EXPECT(!w.orders().queue(thug)->has_current());
        return static_cast<int>(gangs[V].hostility[P]);
    };
    using OK = goc::core::OrderKind;
    EXPECT_EQ(run_on(OK::SmashUpBusiness, B, 120), 153);   // front +33
    EXPECT_EQ(run_on(OK::SmashUpBusiness, C, 120), 120);   // keeper: none
    EXPECT_EQ(run_on(OK::Raid, B, 120), 132);              // front +12
    EXPECT_EQ(run_on(OK::Raid, A, 120), 136);              // host raw +16
    // Floor discipline differs by arm: 0x6DF6E0 floors at 106, the host's
    // own vt+0x6C raw add does not.
    EXPECT_EQ(run_on(OK::Raid, B, 40), 106);
    EXPECT_EQ(run_on(OK::Raid, A, 40), 56);
    EXPECT_EQ(run_on(OK::Raid, C, 120), 120);
    // Bomb on the tag-30 host: +100 direct, THEN the cascade scales
    // a class-30 victim's book by 140% (0x4DE430 cases 28-31): 140 -> 196.
    EXPECT_EQ(run_on(OK::BombBusiness, A, 40), 196);
    EXPECT_EQ(run_on(OK::TorchBusiness, B, 120), 186);     // front +66
    // Let the thrown bomb + planted incendiary burn out before the person
    // legs: the detonations post no hostility at all (the old
    // window echo was invented; the direct bumps landed at the throw).
    for (int i = 0; i < 600 && !w.fire().projectiles().empty(); ++i)
        w.debug_run_ticks(1);
    EXPECT(w.fire().projectiles().empty());
    // pin: nine strikes + two detonations against V's assets left
    // V's +0x52C event window untouched (retail has no writer for it; the
    // recode's former +16 echo per strike double-booked the constants).
    for (const auto& row : gangs[V].hostility_window)
        EXPECT_EQ(static_cast<int>(row[P]), 0);
    std::printf("  smash/raid/bomb/torch direct bumps pinned (civilian "
                "keeper: none)\n");

    // Assault on a gang-V hood: +16 on V's book at the landed beating.
    std::size_t vhood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && vhood == SIZE_MAX; ++i)
        if (i != front && all[i].kind == goc::core::EntityKind::Person &&
            all[i].alive && all[i].on_map() && all[i].gang == vg &&
            all[i].raw_tag == 29)
            vhood = i;
    EXPECT(vhood != SIZE_MAX);
    if (vhood == SIZE_MAX) return;
    w.orders().clear(vhood);
    all[thug].intimidation = 255;
    EXPECT(park_near(A, 1));
    all[vhood].fine_col = all[thug].fine_col;
    all[vhood].fine_row = all[thug].fine_row;
    gangs[V].hostility[P] = 120;
    goc::core::Order oa;
    oa.kind = OK::AssaultPerson;
    oa.target_index1 = static_cast<std::uint32_t>(vhood) + 1;
    oa.target_id = all[vhood].id;
    w.orders().clear(thug);
    w.orders().assign(thug, oa);
    for (int i = 0; i < 2000 && w.orders().queue(thug)->has_current(); ++i)
        w.debug_run_ticks(1);
    EXPECT(!w.orders().queue(thug)->has_current());
    EXPECT_EQ(static_cast<int>(gangs[V].hostility[P]), 136);

    // Kidnap debrief: a civilian carrying gang V (the deterministic grab of
    // the kidnap pins) — the finished kidnap books +16 on V.
    std::size_t vict = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && vict == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 16)
            vict = i;
    EXPECT(vict != SIZE_MAX);
    if (vict == SIZE_MAX) return;
    all[vict].gang = vg;
    all[vict].fine_col = all[thug].fine_col;
    all[vict].fine_row = all[thug].fine_row;
    gangs[V].hostility[P] = 120;
    goc::core::Order ok;
    ok.kind = OK::Kidnap;
    ok.target_index1 = static_cast<std::uint32_t>(vict) + 1;
    // A short home leg (the thug was teleported away from his spawn
    // anchor): custody registers at his current pavement cell.
    ok.dest_col = all[thug].fine_col;
    ok.dest_row = all[thug].fine_row;
    w.orders().clear(thug);
    w.orders().assign(thug, ok);
    for (int i = 0; i < 6000 && w.orders().queue(thug)->has_current(); ++i)
        w.debug_run_ticks(1);
    EXPECT(!w.orders().queue(thug)->has_current());
    EXPECT_EQ(static_cast<int>(gangs[V].hostility[P]), 136);
    EXPECT_EQ(w.orders().abductions().size(), 1u);
    if (w.orders().abductions().size() != 1u) return;
    EXPECT(w.orders().abductions()[0].held);

    // Prisoner record weekly tick: a civilian (tag 16) carries no record
    // (0x4D45B0 registers tags 26/27/28/31 only) — no weekly bump...
    gangs[V].hostility[P] = 120;
    w.debug_run_weekly_knowledge();
    EXPECT_EQ(static_cast<int>(gangs[V].hostility[P]), 120);
    // ...a tag-28 captive's gang books +16 for each of the record's first
    // four weeks (the count is tested BEFORE its step), then nothing.
    all[vict].raw_tag = 28;
    w.orders().abductions_mutable()[0].weeks_held = 0;
    for (int wk = 0; wk < 4; ++wk) {
        w.debug_run_weekly_knowledge();
        EXPECT_EQ(static_cast<int>(gangs[V].hostility[P]), 120 + 16 * (wk + 1));
    }
    w.debug_run_weekly_knowledge();
    EXPECT_EQ(static_cast<int>(gangs[V].hostility[P]), 184);
    EXPECT_EQ(static_cast<int>(w.orders().abductions()[0].weeks_held), 5);
    std::printf("  assault +16, kidnap debrief +16, prisoner weeks 0-3 +16 "
                "each (week 4: none)\n");
}

// The job-card options' sim consumers — the Crime.xtx
// crew band + Public/Private risk pick (0x5B8DC0/0x437DC0), and the
// Public/Private radius of the 0x4DE430 cascade walk (5 blocks / 2).
// RE-PINNED the walk itself: the old pin booked HOSTILITY at 8x/48x
// of a repair-bill "damage value" with 48x on the struck master; retail
// books FEAR (0x5A2BB0 = +0x1C) at 8 or 48 x a FIXED per-order a2 / 100 —
// 48 when the walked cell's racket is the PERP's own gang — plus 8*a2/100
// hostility toward every gang claiming the walked block, over the INNER
// 3x3 only; the class-15 victim keeper books another 48*a2/100 fear, and a
// class-30 gang host's book scales by (100 + a2/10)% through a BYTE-wide
// setter (the retail wrap above 255) with the 106 floor.
GOC_TEST(violence_ext08_jobcard_options) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    using OK = goc::core::OrderKind;

    // --- crew band + risk pair, straight off the authored table ------------
    int lo = 0, hi = 0;
    w.order_crew_range(OK::CollectProtection, &lo, &hi);
    EXPECT_EQ(lo, 1);
    EXPECT_EQ(hi, 10);   // collect row: manpower 1, max 10
    w.order_crew_range(OK::BombBusiness, &lo, &hi);
    EXPECT_EQ(lo, 1);
    EXPECT_EQ(hi, 4);    // bomb row: 1..4 (the manual's "1..4" band)
    EXPECT_EQ(w.order_risk(OK::BombBusiness, false), 8);   // risk (public)
    EXPECT_EQ(w.order_risk(OK::BombBusiness, true), 6);    // risk (private)
    EXPECT_EQ(w.order_risk(OK::TorchBusiness, false), 8);
    EXPECT_EQ(w.order_risk(OK::TorchBusiness, true), 4);
    EXPECT_EQ(w.order_risk(OK::SmashUpBusiness, false), 6);
    EXPECT_EQ(w.order_risk(OK::SmashUpBusiness, true), 4);
    EXPECT_EQ(w.order_risk(OK::GoTo, false), 0);           // non-crimes: 0

    // --- the 0x4DE430 cascade walk ----------------------------------
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    // Civilian keepers' shops in the inner 3x3: the struck one; a far
    // witness 3..5 blocks away (inside the public radius, outside the
    // private one); a near witness inside 2 blocks.
    const auto keeper_shop = [](const goc::core::Cell& c) {
        const int sx = c.fine_col % 5, sy = c.fine_row % 5;
        return c.type >= 1 && c.type <= 10 && c.occupied &&
               c.runner_gang < 0 && !c.premises && c.master_col == 0xFFFF &&
               c.master_row == 0xFFFF && sx >= 1 && sx <= 3 && sy >= 1 &&
               sy <= 3;
    };
    goc::core::Cell* struck = nullptr;
    for (auto& c : grid.cells_mutable())
        if (keeper_shop(c)) { struck = &c; break; }
    EXPECT(struck != nullptr);
    if (!struck) return;
    const int sbc = struck->fine_col / 5, sbr = struck->fine_row / 5;
    goc::core::Cell* far_biz = nullptr;
    goc::core::Cell* near_biz = nullptr;
    for (auto& c : grid.cells_mutable()) {
        if (&c == struck || !keeper_shop(c)) continue;
        const int bd = std::max(std::abs(c.fine_col / 5 - sbc),
                                std::abs(c.fine_row / 5 - sbr));
        if (!far_biz && bd >= 3 && bd <= 5) far_biz = &c;
        if (!near_biz && bd >= 1 && bd <= 2) near_biz = &c;
        if (far_biz && near_biz) break;
    }
    EXPECT(far_biz != nullptr);
    EXPECT(near_biz != nullptr);
    if (!far_biz || !near_biz) return;

    std::vector<goc::core::GangDef> gangs(4);
    for (auto& g : gangs) g.active = true;
    goc::core::FireContext fc;
    fc.grid = &grid;
    fc.gangs = &gangs;
    const int perp = 1;
    // Stage: the struck shop is racketed by the PERP's own gang (48 arm),
    // the witnesses by nobody / gang 2 (8 arm); the near witness's block
    // carries claims for gangs 0 and 3 only (the hostility rider); the
    // struck and far blocks carry none.
    struck->racket_gang = static_cast<std::int8_t>(perp);
    far_biz->racket_gang = -1;
    near_biz->racket_gang = 2;
    const auto set_claims = [&](const goc::core::Cell& c,
                                std::array<std::uint8_t, 4> v) {
        auto* cl = const_cast<std::array<std::uint8_t, 4>*>(
            grid.block_claims(c.fine_col / 5u, c.fine_row / 5u));
        if (cl) *cl = v;
    };
    set_claims(*struck, {0, 0, 0, 0});
    set_claims(*far_biz, {0, 0, 0, 0});
    set_claims(*near_biz, {1, 0, 0, 1});
    const auto stage = [&]() {
        for (goc::core::Cell* c : {struck, far_biz, near_biz})
            for (int g = 0; g < 4; ++g) {
                c->occ_fear[g] = 100;
                c->occ_hostility[g] = 100;
            }
    };
    goc::core::FireSystem::CascadeVictim keeper;
    keeper.cls = 15;
    keeper.fine_col = struck->fine_col;
    keeper.fine_row = struck->fine_row;
    keeper.keeper = struck;

    // PUBLIC (radius 5), smash magnitude 100.
    stage();
    goc::core::FireSystem::violence_cascade(fc, perp, 100, keeper, false);
    // victim keeper +48, walk +48 (racket == perp): fear only.
    EXPECT_EQ(static_cast<int>(struck->occ_fear[perp]), 196);
    EXPECT_EQ(static_cast<int>(struck->occ_hostility[perp]), 100);
    EXPECT_EQ(static_cast<int>(far_biz->occ_fear[perp]), 108);    // +8
    EXPECT_EQ(static_cast<int>(near_biz->occ_fear[perp]), 108);   // +8
    // The claims rider: +8 hostility toward gangs 0 and 3 on near's block.
    EXPECT_EQ(static_cast<int>(near_biz->occ_hostility[0]), 108);
    EXPECT_EQ(static_cast<int>(near_biz->occ_hostility[3]), 108);
    EXPECT_EQ(static_cast<int>(near_biz->occ_hostility[perp]), 100);
    EXPECT_EQ(static_cast<int>(far_biz->occ_hostility[0]), 100);
    // Other gangs' fear never moves.
    EXPECT_EQ(static_cast<int>(near_biz->occ_fear[2]), 100);

    // PRIVATE (radius 2): the far witness stays put, the near one books.
    stage();
    goc::core::FireSystem::violence_cascade(fc, perp, 100, keeper, true);
    EXPECT_EQ(static_cast<int>(far_biz->occ_fear[perp]), 100);
    EXPECT_EQ(static_cast<int>(near_biz->occ_fear[perp]), 108);

    // A bomb (400) saturates: keeper 100+192+192 -> 255.
    stage();
    goc::core::FireSystem::violence_cascade(fc, perp, 400, keeper, false);
    EXPECT_EQ(static_cast<int>(struck->occ_fear[perp]), 255);
    EXPECT_EQ(static_cast<int>(far_biz->occ_fear[perp]), 132);    // +32

    // No victim object (a3 == null): nothing at all.
    stage();
    goc::core::FireSystem::violence_cascade(
        fc, perp, 400, goc::core::FireSystem::CascadeVictim{}, false);
    EXPECT_EQ(static_cast<int>(struck->occ_fear[perp]), 100);
    EXPECT_EQ(static_cast<int>(near_biz->occ_fear[perp]), 100);
    // Class 23 ends at the first switch: no walk.
    goc::core::FireSystem::CascadeVictim c23 = keeper;
    c23.cls = 23;
    c23.keeper = nullptr;
    goc::core::FireSystem::violence_cascade(fc, perp, 400, c23, false);
    EXPECT_EQ(static_cast<int>(near_biz->occ_fear[perp]), 100);

    // Class-30 gang host: book *= (100 + a2/10)%, BYTE-wide, floor 106.
    goc::core::FireSystem::CascadeVictim host;
    host.cls = 30;
    host.gang = 2;
    host.fine_col = struck->fine_col;
    host.fine_row = struck->fine_row;
    gangs[2].hostility[perp] = 150;
    goc::core::FireSystem::violence_cascade(fc, perp, 100, host, false);
    EXPECT_EQ(static_cast<int>(gangs[2].hostility[perp]), 165);   // x1.10
    gangs[2].hostility[perp] = 150;
    goc::core::FireSystem::violence_cascade(fc, perp, 400, host, false);
    EXPECT_EQ(static_cast<int>(gangs[2].hostility[perp]), 210);   // x1.40
    gangs[2].hostility[perp] = 220;   // e.g. after the bomb's direct +100
    goc::core::FireSystem::violence_cascade(fc, perp, 400, host, false);
    EXPECT_EQ(static_cast<int>(gangs[2].hostility[perp]), 106);   // 308&255=52
    std::printf("  cascade walk: keeper fear +48+48, witnesses +8 (public) / "
                "far +0 (private), claims rider +8; host book 150 -> 165 / "
                "210, 220 -> 106 (byte wrap)\n");
}

// The intimidate roll 0x4DE030 compares the VICTIM's resistance
// (0x5A4400 = (hostility - fear + 256) >> 1, ecx = the target @0x4DE0EF)
// against intimidation + 120 - not the target's stealth - and the outcome
// follows the victim class table: a shop keeper (reached through the SITE
// target, the 0x4D1200 +0x1C == null branch) under no racket or ours books
// hostility -32 / fear +32 and takes OUR racket (cell vt+0xB4); a rival's
// racket changes nothing; a resist files the crime only over the >200
// channel; a civilian succeeds (a witness is struck only from a crime that
// lists the INTIMIDATOR - the retail `push edi` key); police and the other
// default classes fail. The old port's cell fear +32 / hostility -16 at the
// victim's feet and loyalty -32 for every class are gone.
GOC_TEST(violence_intimidate_roll_and_outcomes_ord6) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all =
        const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    auto& mv = w.movement();
    auto& crimes = w.justice().crimes_mutable();
    using OK = goc::core::OrderKind;

    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    EXPECT(g >= 0 && g < 4);
    if (g < 0 || g > 3) return;
    const auto G = static_cast<std::size_t>(g);
    const int rival = (g + 1) % 4;
    all[thug].intimidation = 100;   // the roll's bar: resistance >= 220

    // Runs one order to completion; true when it reported a plain failure.
    const auto run = [&](const goc::core::Order& o) {
        bool failed = false;
        w.orders().clear(thug);
        w.orders().assign(thug, o);
        for (int t = 0; t < 2000 && w.orders().queue(thug)->has_current(); ++t) {
            w.debug_run_ticks(1);
            for (const auto& fb : w.orders().feedback())
                if (fb.entity_index == thug && fb.kind == OK::IntimidatePerson &&
                    fb.reason == goc::core::kRefusalNone)
                    failed = true;
        }
        EXPECT(!w.orders().queue(thug)->has_current());
        return failed;
    };
    const auto park_beside = [&](std::size_t who, int col, int row) {
        for (int r = 1; r <= 4; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (!mv.walkable(col + dx, row + dy)) continue;
                    all[who].fine_col = static_cast<std::uint16_t>(col + dx);
                    all[who].fine_row = static_cast<std::uint16_t>(row + dy);
                    return true;
                }
        return false;
    };
    const auto count_intimidate_crimes = [&] {
        int n = 0;
        for (const auto& c : w.justice().crimes())
            if (c.order_type == 0x13) ++n;
        return n;
    };

    // ---- Person targets (the +0x1C person branch) ----------------------
    std::size_t civ = SIZE_MAX, cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive ||
            !all[i].on_map())
            continue;
        if (all[i].raw_tag == 16 && civ == SIZE_MAX) civ = i;
        if (all[i].raw_tag == 17 && cop == SIZE_MAX) cop = i;
    }
    EXPECT(civ != SIZE_MAX && cop != SIZE_MAX);
    if (civ == SIZE_MAX || cop == SIZE_MAX) return;
    const auto person_order = [&](std::size_t who) {
        EXPECT(park_beside(who, all[thug].fine_col, all[thug].fine_row));
        goc::core::Order o;
        o.kind = OK::IntimidatePerson;
        o.target_index1 = static_cast<std::uint32_t>(who) + 1;
        o.target_id = all[who].id;
        return o;
    };
    crimes.clear();
    // Re-pin: persons roll their OWN 0x5A4400 resistance now - pin the
    // civilian at the neutral pair (128) so the success arms below hold.
    all[civ].attitude_hostility[G] = 128;
    all[civ].attitude_fear[G] = 128;
    // A civilian who witnessed nothing: success, fear +10 on the person
    // (0x5A2BB0 @0x4DE2CE), nothing booked on the cell.
    {
        const std::uint8_t loyalty0 = all[civ].loyalty;
        const goc::core::Order o = person_order(civ);
        const goc::core::Cell* feet = grid.at(all[civ].fine_col, all[civ].fine_row);
        const int fear0 = feet ? feet->occ_fear[G] : -1;
        const int host0 = feet ? feet->occ_hostility[G] : -1;
        EXPECT(!run(o));
        EXPECT_EQ(static_cast<int>(all[civ].attitude_fear[G]), 138);
        EXPECT_EQ(static_cast<int>(all[civ].attitude_hostility[G]), 128);
        EXPECT_EQ(static_cast<int>(all[civ].loyalty), static_cast<int>(loyalty0));
        if (feet) {
            EXPECT_EQ(static_cast<int>(feet->occ_fear[G]), fear0);
            EXPECT_EQ(static_cast<int>(feet->occ_hostility[G]), host0);
        }
    }
    // A witness: struck only from the first police-docket crime listing the
    // INTIMIDATOR (value -= value/5); a crime listing just the witness keeps
    // him. Then the FBI docket answers when no police crime lists the actor.
    {
        const auto civ1 = static_cast<std::uint32_t>(civ) + 1;
        const auto thug1 = static_cast<std::uint32_t>(thug) + 1;
        goc::core::CrimeEvent only_witness;
        only_witness.serial = 9001;
        only_witness.owner = 0;
        only_witness.suspicion = 100;
        only_witness.witnesses = {civ1};
        goc::core::CrimeEvent with_actor = only_witness;
        with_actor.serial = 9002;
        with_actor.witnesses = {thug1, civ1};
        crimes.push_back(only_witness);
        crimes.push_back(with_actor);
        EXPECT(!run(person_order(civ)));
        EXPECT_EQ(crimes[0].witnesses.size(), 1u);    // untouched
        EXPECT_EQ(crimes[0].suspicion, 100);
        EXPECT_EQ(crimes[1].witnesses.size(), 1u);    // the witness struck
        EXPECT(crimes[1].witnesses.size() == 1u && crimes[1].witnesses[0] == thug1);
        EXPECT_EQ(crimes[1].suspicion, 80);           // 100 + 100/-5

        crimes.clear();
        goc::core::CrimeEvent police_w = only_witness;   // no actor listed
        goc::core::CrimeEvent fbi = with_actor;
        fbi.serial = 9003;
        fbi.owner = 1;
        fbi.suspicion = 52;
        crimes.push_back(police_w);
        crimes.push_back(fbi);
        EXPECT(!run(person_order(civ)));
        EXPECT_EQ(crimes[0].witnesses.size(), 1u);
        EXPECT_EQ(crimes[1].witnesses.size(), 1u);
        EXPECT_EQ(crimes[1].suspicion, 42);           // 52 - 52/5
        crimes.clear();
        EXPECT_EQ(static_cast<int>(all[civ].attitude_fear[G]), 138);   // no +10
    }
    // (person arm): a civilian whose resistance clears the bar
    // (h 255 / f 0 -> 255 >= 100 + 120) resists; the crime files only when
    // his +0x20 channel toward the gang runs over 200 (0x5A4380 @0x4DE2FE).
    {
        all[civ].attitude_hostility[G] = 255;
        all[civ].attitude_fear[G] = 0;
        all[civ].attitude_crime[G] = 200;
        EXPECT(run(person_order(civ)));
        EXPECT_EQ(count_intimidate_crimes(), 0);
        EXPECT_EQ(static_cast<int>(all[civ].attitude_fear[G]), 0);   // no +10
        all[civ].attitude_crime[G] = 201;
        EXPECT(run(person_order(civ)));
        EXPECT_EQ(count_intimidate_crimes(), 1);
        crimes.clear();
        all[civ].attitude_crime[G] = 0;
    }
    // A constable: the default arm - the order fails, no crime filed (his
    // +0x20 channel pinned under the 200 gate).
    all[cop].attitude_crime[G] = 0;
    EXPECT(run(person_order(cop)));
    EXPECT_EQ(count_intimidate_crimes(), 0);
    std::printf("  persons: civilian ok (fear +10), witness struck "
                "via the actor-keyed docket lookup (100 -> 80, FBI 52 -> 42), "
                "constable fails\n");

    // ---- Site targets: the shop keeper (class 15) -----------------------
    const auto pavement_beside = [&](const goc::core::Cell& c) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if ((dx != 0 || dy != 0) &&
                    mv.walkable(c.fine_col + dx, c.fine_row + dy))
                    return true;
        return false;
    };
    std::vector<goc::core::Cell*> shops;
    for (auto& c : grid.cells_mutable()) {
        if ((c.type != 3 && c.type != 9) || !c.occupied || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0 || c.runner_entity != 0)
            continue;
        if (c.closed_weeks != 0 || !pavement_beside(c)) continue;
        shops.push_back(&c);
        if (shops.size() == 4) break;
    }
    EXPECT_EQ(shops.size(), 4u);
    if (shops.size() < 4) return;
    const auto site_order = [&](goc::core::Cell& k, int h, int f) {
        k.occ_hostility[G] = static_cast<std::uint8_t>(h);
        k.occ_fear[G] = static_cast<std::uint8_t>(f);
        EXPECT(park_beside(thug, k.fine_col, k.fine_row));
        goc::core::Order o;
        o.kind = OK::IntimidatePerson;   // no person named: the site branch
        o.dest_col = k.fine_col;
        o.dest_row = k.fine_row;
        return o;
    };
    // Success (resistance (100-40+256)>>1 = 158 < 220): -32/+32 and the
    // racket-owner setter installs OUR racket (+ knownness, tier stamp).
    goc::core::Cell& k1 = *shops[0];
    EXPECT(!run(site_order(k1, 100, 40)));
    EXPECT_EQ(static_cast<int>(k1.occ_hostility[G]), 68);
    EXPECT_EQ(static_cast<int>(k1.occ_fear[G]), 72);
    EXPECT_EQ(static_cast<int>(k1.racket_gang), g);
    EXPECT(k1.known_to(g));
    {
        const auto* tiers = grid.block_prot_levels(k1.fine_col / 5u, k1.fine_row / 5u);
        const int tier = (tiers && (*tiers)[G] > 0) ? (*tiers)[G] : 2;
        EXPECT_EQ(static_cast<int>(k1.racket_level), tier);
    }
    // Our own racket: the attitude swing lands again, the racket stays.
    // W4 (main's approval): 0x4D8EA0 case 0x13 skips a shop flagged 4 / 2 / 0x10, and the
    // first roll flagged it 0x10.
    k1.order_flags = 0;
    EXPECT(!run(site_order(k1, 100, 40)));
    EXPECT_EQ(static_cast<int>(k1.occ_hostility[G]), 68);
    EXPECT_EQ(static_cast<int>(k1.racket_gang), g);
    // A rival's racket: the roll passes (no failure report) but nothing moves.
    goc::core::Cell& k2 = *shops[1];
    k2.racket_gang = static_cast<std::int8_t>(rival);
    EXPECT(!run(site_order(k2, 100, 40)));
    EXPECT_EQ(static_cast<int>(k2.occ_hostility[G]), 100);
    EXPECT_EQ(static_cast<int>(k2.occ_fear[G]), 40);
    EXPECT_EQ(static_cast<int>(k2.racket_gang), rival);
    // The bar is inclusive: resistance (182+256)>>1 = 219 passes, 184 -> 220
    // resists (>= squad + 120) - and 184 <= 200 files no crime.
    goc::core::Cell& k3 = *shops[2];
    EXPECT(run(site_order(k3, 184, 0)));
    EXPECT_EQ(static_cast<int>(k3.occ_hostility[G]), 184);
    EXPECT_EQ(static_cast<int>(k3.racket_gang), -1);
    EXPECT_EQ(count_intimidate_crimes(), 0);
    // W4 (main's approval): the resist above flagged it 4, which 0x4D8EA0 case 0x13 skips.
    k3.order_flags = 0;
    EXPECT(!run(site_order(k3, 182, 0)));
    EXPECT_EQ(static_cast<int>(k3.occ_hostility[G]), 150);
    EXPECT_EQ(static_cast<int>(k3.racket_gang), g);
    // A hard resist over the >200 channel files the intimidation crime.
    goc::core::Cell& k4 = *shops[3];
    EXPECT(run(site_order(k4, 250, 0)));
    EXPECT_EQ(static_cast<int>(k4.occ_hostility[G]), 250);
    EXPECT_EQ(static_cast<int>(k4.racket_gang), -1);
    EXPECT_EQ(count_intimidate_crimes(), 1);
    std::printf("  keeper: 100/40 -> 68/72 + our racket, rival racket "
                "untouched, bar 219 ok / 220 resists, >200 resist files the "
                "crime\n");
}

// The 0x4DE430 cascade's officials' arms, by VICTIM class and scaled
// by the executor's fixed a2 (the old port wrote them at the DETONATION,
// 8x/4x the repair bill, always toward the perp). Through each official's
// +0x48 record (vt+0x6C = 0x5A2B10, saturating): the mayor org on
// CivicSentiment, the police dept on the justice dept-favor channel.
// 15/16/26-31 anger both by 4*a2/100 toward every gang CLAIMING the
// victim's block; 17/18 mayor +8 / police +16, 19/20 mayor +8 (the FBI dept
// is unmodeled), 21/22 +16/+16, 24 +64/+64, 32 police +64, 33/34 mayor +64
// toward the perp (x a2/100); 25/35 move no modeled channel.
GOC_TEST(violence_cascade_officials_arms_ord7) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    auto& mayor = w.mayor_sentiment().hostility;
    auto& police = w.justice().dept_favor_mutable();
    goc::core::FireContext fc;
    fc.grid = &grid;
    fc.mayor = &w.mayor_sentiment();
    fc.justice = &w.justice();
    const auto reset = [&] {
        for (std::size_t g = 0; g < 4; ++g) {
            mayor[g] = 0;
            police[g] = 0;
        }
    };
    using FS = goc::core::FireSystem;
    // A person victim standing in block (0,0); its claims cleared so the
    // walk classes' claims arm stays out of the per-perp legs.
    auto* b00 = grid.block_claims_mutable(0, 0);
    EXPECT(b00 != nullptr);
    if (!b00) return;
    *b00 = {0, 0, 0, 0};
    const auto person = [](int cls) {
        FS::CascadeVictim v;
        v.cls = cls;
        v.fine_col = 2;
        v.fine_row = 2;
        return v;
    };
    struct Arm { int cls, a2, mayor, police; };
    const Arm arms[] = {
        {17, 200, 16, 32},   // a cop killed (kill a2 = 200)
        {18, 100, 8, 16},
        {19, 200, 16, 0},    // FBI victim: the FBI dept carries no state
        {20, 100, 8, 0},
        {21, 100, 16, 16},
        {22, 200, 32, 32},
        {24, 100, 64, 64},
        {32, 100, 0, 64},
        {33, 100, 64, 0},
        {34, 200, 128, 0},
        {25, 400, 0, 0},
        {35, 400, 0, 0},
        {23, 400, 0, 0},     // the first switch's default: nothing
    };
    for (const Arm& a : arms) {
        reset();
        FS::violence_cascade(fc, /*perp*/ 0, a.a2, person(a.cls), false);
        EXPECT_EQ(static_cast<int>(mayor[0]), a.mayor);
        EXPECT_EQ(static_cast<int>(police[0]), a.police);
        for (std::size_t g = 1; g < 4; ++g) {
            EXPECT_EQ(static_cast<int>(mayor[g]), 0);
            EXPECT_EQ(static_cast<int>(police[g]), 0);
        }
    }
    // Saturating adds (0x5A2B10): 250 + 64 -> 255 on both channels.
    reset();
    mayor[0] = 250;
    police[0] = 250;
    FS::violence_cascade(fc, 0, 100, person(24), false);
    EXPECT_EQ(static_cast<int>(mayor[0]), 255);
    EXPECT_EQ(static_cast<int>(police[0]), 255);
    // The claims arm: a civilian victim on a block gangs 1 and 3 claim, the
    // perp (gang 0) not among them -> 4*a2/100 toward gangs 1 and 3 only.
    reset();
    *b00 = {0, 2, 0, 1};
    FS::violence_cascade(fc, 0, 100, person(16), false);
    EXPECT_EQ(static_cast<int>(mayor[0]), 0);
    EXPECT_EQ(static_cast<int>(mayor[1]), 4);
    EXPECT_EQ(static_cast<int>(mayor[3]), 4);
    EXPECT_EQ(static_cast<int>(police[1]), 4);
    EXPECT_EQ(static_cast<int>(police[3]), 4);
    EXPECT_EQ(static_cast<int>(police[2]), 0);
    reset();
    FS::violence_cascade(fc, 0, 400, person(30), true);   // gang host, bomb
    EXPECT_EQ(static_cast<int>(mayor[1]), 16);
    EXPECT_EQ(static_cast<int>(police[3]), 16);
    *b00 = {0, 0, 0, 0};

    // Through a real executor: a smash-up (a2 = 100) of a civilian keeper's
    // shop on a block gang X claims angers the officials at X, not the perp.
    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    auto& all =
        const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& mv = w.movement();
    const int g = all[thug].gang;
    const int x = (g + 2) % 4;
    goc::core::Cell* shop = nullptr;
    for (auto& c : grid.cells_mutable()) {
        if ((c.type != 3 && c.type != 9) || !c.occupied || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.racket_gang >= 0)
            continue;
        bool beside = false;
        for (int dy = -1; dy <= 1 && !beside; ++dy)
            for (int dx = -1; dx <= 1 && !beside; ++dx)
                if ((dx || dy) && mv.walkable(c.fine_col + dx, c.fine_row + dy)) {
                    all[thug].fine_col = static_cast<std::uint16_t>(c.fine_col + dx);
                    all[thug].fine_row = static_cast<std::uint16_t>(c.fine_row + dy);
                    beside = true;
                }
        if (beside) {
            shop = &c;
            break;
        }
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    auto* sc = grid.block_claims_mutable(shop->fine_col / 5u, shop->fine_row / 5u);
    EXPECT(sc != nullptr);
    if (!sc) return;
    *sc = {0, 0, 0, 0};
    (*sc)[static_cast<std::size_t>(x)] = 1;
    reset();
    goc::core::Order o;
    o.kind = goc::core::OrderKind::SmashUpBusiness;
    o.dest_col = shop->fine_col;
    o.dest_row = shop->fine_row;
    w.orders().clear(thug);
    w.orders().assign(thug, o);
    for (int t = 0; t < 2000 && w.orders().queue(thug)->has_current(); ++t)
        w.debug_run_ticks(1);
    EXPECT(!w.orders().queue(thug)->has_current());
    EXPECT_EQ(static_cast<int>(mayor[static_cast<std::size_t>(x)]), 4);
    EXPECT_EQ(static_cast<int>(police[static_cast<std::size_t>(x)]), 4);
    EXPECT_EQ(static_cast<int>(mayor[static_cast<std::size_t>(g)]), 0);
    std::printf("  officials' arms per class pinned; claims arm 4*a2/100 toward "
                "the claimants; smash on gang %d's turf -> mayor/police +4 at "
                "gang %d (perp gang %d untouched)\n",
                x, x, g);
}

// Kill and Assault run the 0x4DE430 cascade with the PERSON victim -
// the kill exec at 200 once the target is dead (0x4D6E40 ph2 @0x4D78C0),
// the assault exec at 100 at ph5 (0x4D6060 @0x4D6DC4) - and the mission
// debrief adds 50 on a target still alive (0x49B700 -> 0x4D79E0 kill /
// 0x4D7AD0 assault). Read off the officials' channels (arms): an
// assaulted constable (class 17) books mayor 8+4 / police 16+8 toward the
// perp; a civilian killed indoors on gang X's block books the claims arm
// 4*200/100 = 8 at X (dead: no debrief); a kill that fails on a live
// target books the debrief's 4*50/100 = 2 at X.
GOC_TEST(violence_kill_assault_cascades_ord8) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all =
        const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    auto& mv = w.movement();
    auto& mayor = w.mayor_sentiment().hostility;
    auto& police = w.justice().dept_favor_mutable();
    const auto reset = [&] {
        for (std::size_t i = 0; i < 4; ++i) {
            mayor[i] = 0;
            police[i] = 0;
        }
    };
    using OK = goc::core::OrderKind;
    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    EXPECT(g >= 0 && g < 4);
    if (g < 0 || g > 3) return;
    const auto G = static_cast<std::size_t>(g);
    const int x = (g + 2) % 4;
    const auto X = static_cast<std::size_t>(x);
    all[thug].intimidation = 255;
    all[thug].firearms = 255;
    const auto run = [&](const goc::core::Order& o) {
        w.orders().clear(thug);
        w.orders().assign(thug, o);
        for (int t = 0; t < 3000 && w.orders().queue(thug)->has_current(); ++t)
            w.debug_run_ticks(1);
        EXPECT(!w.orders().queue(thug)->has_current());
    };
    const auto claim_only = [&](std::uint32_t col, std::uint32_t row) {
        auto* c = grid.block_claims_mutable(col / 5u, row / 5u);
        EXPECT(c != nullptr);
        if (c) {
            *c = {0, 0, 0, 0};
            (*c)[X] = 1;
        }
    };

    // (1) Assault a constable: ph5's 100 + the debrief's 50 on class 17.
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 17)
            cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    bool placed = false;
    for (int dy = -1; dy <= 1 && !placed; ++dy)
        for (int dx = -1; dx <= 1 && !placed; ++dx)
            if ((dx || dy) &&
                mv.walkable(all[thug].fine_col + dx, all[thug].fine_row + dy)) {
                all[cop].fine_col =
                    static_cast<std::uint16_t>(all[thug].fine_col + dx);
                all[cop].fine_row =
                    static_cast<std::uint16_t>(all[thug].fine_row + dy);
                placed = true;
            }
    EXPECT(placed);
    w.orders().clear(cop);
    mv.set_controlled(cop, true);
    reset();
    {
        goc::core::Order o;
        o.kind = OK::AssaultPerson;
        o.target_index1 = static_cast<std::uint32_t>(cop) + 1;
        o.target_id = all[cop].id;
        run(o);
    }
    EXPECT(all[cop].alive);
    EXPECT_EQ(static_cast<int>(mayor[G]), 12);    // 8*100/100 + 8*50/100
    EXPECT_EQ(static_cast<int>(police[G]), 24);   // 16*100/100 + 16*50/100
    mv.set_controlled(cop, false);

    // (2) Kill a civilian holed up inside a shop on gang X's block: the
    // strike lands (civilians never defend), the dead victim's cascade at
    // 200 books the claims arm at X; no debrief on a dead target.
    goc::core::Cell* house = nullptr;
    for (auto& c : grid.cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (mv.walkable(c.fine_col, c.fine_row)) continue;   // interior only
        bool doorstep = false;
        for (int dy = -1; dy <= 1 && !doorstep; ++dy)
            for (int dx = -1; dx <= 1 && !doorstep; ++dx)
                if (mv.walkable(c.fine_col + dx, c.fine_row + dy)) {
                    doorstep = true;
                    all[thug].fine_col = static_cast<std::uint16_t>(c.fine_col + dx);
                    all[thug].fine_row = static_cast<std::uint16_t>(c.fine_row + dy);
                }
        if (!doorstep) continue;
        bool occupied_by_person = false;   // no defender may stand inside
        for (const auto& p : all) {
            if (p.kind != goc::core::EntityKind::Person || !p.alive) continue;
            const goc::core::Cell* pc = grid.at(p.fine_col, p.fine_row);
            if (pc && (pc == &c || (pc->master_col == c.fine_col &&
                                    pc->master_row == c.fine_row)))
                occupied_by_person = true;
        }
        if (occupied_by_person) continue;
        house = &c;
        break;
    }
    EXPECT(house != nullptr);
    if (!house) return;
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && civ == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 16)
            civ = i;
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    all[civ].fine_col = house->fine_col;
    all[civ].fine_row = house->fine_row;
    w.orders().clear(civ);
    mv.set_controlled(civ, true);
    claim_only(house->fine_col, house->fine_row);
    reset();
    {
        goc::core::Order o;
        o.kind = OK::KillPerson;
        o.target_index1 = static_cast<std::uint32_t>(civ) + 1;
        o.target_id = all[civ].id;
        all[thug].weapon = 9;   // Re-pin: armed (0x4D6E40 ph0)
        run(o);
    }
    EXPECT(!all[civ].alive);
    EXPECT(all[thug].alive);
    EXPECT_EQ(static_cast<int>(mayor[X]), 8);
    EXPECT_EQ(static_cast<int>(police[X]), 8);
    EXPECT_EQ(static_cast<int>(mayor[G]), 0);

    // (3) A kill that fails on a live target (lost to custody): the debrief
    // books 4*50/100 = 2 at the claimant of his last block.
    std::size_t civ2 = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && civ2 == SIZE_MAX; ++i)
        if (i != civ && all[i].kind == goc::core::EntityKind::Person &&
            all[i].alive && all[i].on_map() && all[i].raw_tag == 16)
            civ2 = i;
    EXPECT(civ2 != SIZE_MAX);
    if (civ2 == SIZE_MAX) return;
    claim_only(all[civ2].fine_col, all[civ2].fine_row);
    all[civ2].custody = true;
    reset();
    {
        goc::core::Order o;
        o.kind = OK::KillPerson;
        o.target_index1 = static_cast<std::uint32_t>(civ2) + 1;
        o.target_id = all[civ2].id;
        run(o);
    }
    EXPECT(all[civ2].alive);
    EXPECT_EQ(static_cast<int>(mayor[X]), 2);
    EXPECT_EQ(static_cast<int>(police[X]), 2);
    all[civ2].custody = false;
    std::printf("  assault on a constable: mayor 12 / police 24; indoor kill "
                "on gang %d's block: +8/+8 at gang %d; failed kill on a live "
                "target: debrief +2\n",
                x, x);
}

// An arrest escort whose officer stops running it no longer strands
// its captive. Slot::phase survived OrderSystem::clear() and the dead-slot
// path, so (a) the cuffed suspect stayed arrested + frozen for ever (the
// prisoner pass scans custody only) and (b) the officer's NEXT ArrestEscort
// started at the drag stage with a never-cuffed target. Now clear() and the
// dead slot reset the stage, and the per-tick escort-link upkeep (the
// abduction upkeep's mirror) releases a captive whose officer is gone or no
// longer escorts him.
GOC_TEST(violence_arrest_escort_strand_released_ord13) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all =
        const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& mv = w.movement();
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 17)
            cop = i;
    const std::size_t sus = find_gangster(w);   // a field unit on pavement
    EXPECT(cop != SIZE_MAX && sus != SIZE_MAX);
    if (cop == SIZE_MAX || sus == SIZE_MAX) return;
    // Constables start inside their stations: bring this one out onto the
    // suspect's own pavement cell.
    all[cop].fine_col = all[sus].fine_col;
    all[cop].fine_row = all[sus].fine_row;
    const auto park_beside_cop = [&](std::size_t who) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if ((dx || dy) &&
                    mv.walkable(all[cop].fine_col + dx, all[cop].fine_row + dy)) {
                    all[who].fine_col =
                        static_cast<std::uint16_t>(all[cop].fine_col + dx);
                    all[who].fine_row =
                        static_cast<std::uint16_t>(all[cop].fine_row + dy);
                    return true;
                }
        return false;
    };
    const auto arrest_order = [&](std::size_t who) {
        goc::core::Order a;
        a.kind = goc::core::OrderKind::ArrestEscort;
        a.target_index1 = static_cast<std::uint32_t>(who) + 1;
        a.target_id = all[who].id;
        return a;
    };
    const auto cuff = [&]() {
        EXPECT(park_beside_cop(sus));
        w.orders().clear(sus);
        w.orders().clear(cop);
        w.orders().assign(cop, arrest_order(sus));
        w.debug_run_ticks(2);   // contact -> cuffed, the drag stage begins
        EXPECT(all[sus].arrested);
        EXPECT_EQ(all[sus].escort_officer, static_cast<std::uint32_t>(cop) + 1);
    };

    // (1) The officer's book is cleared mid-escort: the captive walks free.
    cuff();
    w.orders().clear(cop);
    w.debug_run_ticks(1);
    EXPECT(!all[sus].arrested);
    EXPECT_EQ(all[sus].escort_officer, 0u);
    EXPECT(!all[sus].custody);
    // (2) The officer's next ArrestEscort starts at the chase stage: a far
    // target is neither cuffed nor dragged onto the officer at once.
    std::size_t far = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && far == SIZE_MAX; ++i)
        if (i != sus && i != cop &&
            all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && !all[i].arrested &&
            std::max(std::abs(all[i].fine_col - all[cop].fine_col),
                     std::abs(all[i].fine_row - all[cop].fine_row)) > 8)
            far = i;
    EXPECT(far != SIZE_MAX);
    if (far == SIZE_MAX) return;
    w.orders().clear(far);
    w.orders().assign(cop, arrest_order(far));
    w.debug_run_ticks(1);
    EXPECT(!all[far].arrested);
    EXPECT(all[far].fine_col != all[cop].fine_col ||
           all[far].fine_row != all[cop].fine_row);
    // (3) The officer dies mid-escort: the captive is released too.
    cuff();
    all[cop].alive = false;
    w.debug_run_ticks(1);
    EXPECT(!all[sus].arrested);
    EXPECT_EQ(all[sus].escort_officer, 0u);
    std::printf("  cleared escort / dead officer release the captive; the next "
                "escort chases first\n");
}

// The order compiler 0x4C8BB0 ORs the small-area bit2 into a bomb /
// smash-up / torch whose destination is a block-CENTRE cell (dest % 5 == 2
// on both axes - the illegal-premises site), on top of whatever the job card
// set (@0x4C94AF / 0x4C959E / 0x4C9635). The recode's assign() is that
// compiler; the bit was only ever set by the app's Private chip.
GOC_TEST(violence_block_centre_forces_small_area_ord14) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    using OK = goc::core::OrderKind;
    const auto queued_flags = [&](OK kind, std::uint16_t col, std::uint16_t row,
                                  std::uint16_t flags) {
        goc::core::Order o;
        o.kind = kind;
        o.dest_col = col;
        o.dest_row = row;
        o.flags = flags;
        w.orders().clear(thug);
        w.orders().assign(thug, o);
        const auto* q = w.orders().queue(thug);
        return (q && q->has_current()) ? q->current()->flags : 0xFFFFu;
    };
    const auto small = [](unsigned f) {
        return (f & goc::core::kOrderAreaSmall) != 0;
    };
    for (OK k : {OK::BombBusiness, OK::SmashUpBusiness, OK::TorchBusiness}) {
        EXPECT(small(queued_flags(k, 12, 17, 0)));      // 12%5 == 17%5 == 2
        EXPECT(!small(queued_flags(k, 12, 18, 0)));     // row off-centre
        EXPECT(!small(queued_flags(k, 13, 17, 0)));     // column off-centre
        EXPECT(small(queued_flags(k, 13, 18, goc::core::kOrderAreaSmall)));
    }
    // Other kinds are never forced.
    EXPECT(!small(queued_flags(OK::Raid, 12, 17, 0)));
    EXPECT(!small(queued_flags(OK::ExtortBusiness, 12, 17, 0)));
    w.orders().clear(thug);
}

// (person victims): the 0x4DE430 first switch scales the
// person victim's OWN pair toward the perp (v6 = 10*a2/100 + 100): a civilian
// non-witness / constable fear := v6*f/100 (0x5A42E0 clamps), a witness civilian
// fear += 32*a2/100, an FBI agent (19) hostility := low byte of
// (20*a2/100+100)*h/100 (vt+0x68 = 0x5A2C50), a gang hood (29) hostility :=
// low byte of v6*h/100, a gangless accountant (26) the fear arm.
GOC_TEST(violence_cascade_person_victim_attitude_sim5) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& store = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = store.all_mutable();
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    std::size_t p = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && p == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].on_map())
            p = i;
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    goc::core::FireContext fc;
    fc.grid = &grid;
    fc.entities = &store;
    const int perp = 1;
    goc::core::FireSystem::CascadeVictim v;
    v.fine_col = all[p].fine_col;
    v.fine_row = all[p].fine_row;
    v.person_index1 = static_cast<std::uint32_t>(p) + 1;
    const auto hit = [&](int cls, int gang, int a2, int h, int f) {
        all[p].gang = gang;
        all[p].attitude_hostility[perp] = static_cast<std::uint8_t>(h);
        all[p].attitude_fear[perp] = static_cast<std::uint8_t>(f);
        all[p].attitude_hostility[2] = 77;
        v.cls = cls;
        goc::core::FireSystem::violence_cascade(fc, perp, a2, v, true);
        EXPECT_EQ(static_cast<int>(all[p].attitude_hostility[2]), 77);  // perp only
    };
    hit(16, -1, 100, 100, 100);   // civilian, no witness: fear 110
    EXPECT_EQ(static_cast<int>(all[p].attitude_fear[perp]), 110);
    EXPECT_EQ(static_cast<int>(all[p].attitude_hostility[perp]), 100);
    hit(17, -1, 200, 100, 250);   // constable, a kill: 250*120/100 -> 255
    EXPECT_EQ(static_cast<int>(all[p].attitude_fear[perp]), 255);
    hit(19, -1, 100, 200, 50);    // FBI agent: 200*120/100 = 240
    EXPECT_EQ(static_cast<int>(all[p].attitude_hostility[perp]), 240);
    EXPECT_EQ(static_cast<int>(all[p].attitude_fear[perp]), 50);
    hit(29, 2, 400, 200, 50);     // hood, a bomb: 200*140/100 = 280 -> 24
    EXPECT_EQ(static_cast<int>(all[p].attitude_hostility[perp]), 24);
    hit(26, -1, 100, 100, 100);   // gangless accountant: the fear arm
    EXPECT_EQ(static_cast<int>(all[p].attitude_fear[perp]), 110);
    EXPECT_EQ(static_cast<int>(all[p].attitude_hostility[perp]), 100);
    hit(26, 0, 100, 100, 100);    // a gang's accountant: hostility 110
    EXPECT_EQ(static_cast<int>(all[p].attitude_hostility[perp]), 110);
    // No entity link (person_index1 = 0): the person arm books nothing.
    v.person_index1 = 0;
    hit(16, -1, 100, 100, 100);
    EXPECT_EQ(static_cast<int>(all[p].attitude_fear[perp]), 100);
}

// The bribe roll 0x4DD6A0 - v14 = briber +0x80 (unmodeled:
// 128) + briber intimidation against the TARGET's 0x5A4400 resistance; a
// fail files crime(0x11) only over the target's +0x20 channel 200; a success
// on a non-witness civilian takes hostility 80% (low byte) and fear 110%.
GOC_TEST(violence_bribe_roll_target_resistance_ord16) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all =
        const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& mv = w.movement();
    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    EXPECT(g >= 0 && g < 4);
    if (g < 0 || g > 3) return;
    const auto G = static_cast<std::size_t>(g);
    w.debug_set_gang_cash(G, 1000000);
    all[thug].intimidation = 100;   // v14 = 228
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && civ == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 16)
            civ = i;
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    w.justice().crimes_mutable().clear();
    const auto bribes_filed = [&] {
        int n = 0;
        for (const auto& c : w.justice().crimes())
            if (c.order_type == 0x11) ++n;
        return n;
    };
    const auto run = [&] {
        bool placed = false;
        for (int r = 1; r <= 4 && !placed; ++r)
            for (int dy = -r; dy <= r && !placed; ++dy)
                for (int dx = -r; dx <= r && !placed; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (!mv.walkable(all[thug].fine_col + dx, all[thug].fine_row + dy))
                        continue;
                    all[civ].fine_col = static_cast<std::uint16_t>(all[thug].fine_col + dx);
                    all[civ].fine_row = static_cast<std::uint16_t>(all[thug].fine_row + dy);
                    placed = true;
                }
        EXPECT(placed);
        goc::core::Order o;
        o.kind = goc::core::OrderKind::BribePerson;
        o.target_index1 = static_cast<std::uint32_t>(civ) + 1;
        o.target_id = all[civ].id;
        o.money = 10;
        w.orders().clear(thug);
        w.orders().assign(thug, o);
        for (int t = 0; t < 2000 && w.orders().queue(thug)->has_current(); ++t)
            w.debug_run_ticks(1);
        EXPECT(!w.orders().queue(thug)->has_current());
    };
    // Resistance 255 >= 228: refused; +0x20 at 200 files nothing, 201 files.
    all[civ].attitude_hostility[G] = 255;
    all[civ].attitude_fear[G] = 0;
    all[civ].attitude_crime[G] = 200;
    const auto paid0 = w.gangs()[G].ledger.purchases_paid;
    run();
    EXPECT_EQ(bribes_filed(), 0);
    EXPECT_EQ(w.gangs()[G].ledger.purchases_paid, paid0);   // no money moved
    EXPECT_EQ(static_cast<int>(all[civ].attitude_hostility[G]), 255);
    all[civ].attitude_crime[G] = 201;
    run();
    EXPECT_EQ(bribes_filed(), 1);
    w.justice().crimes_mutable().clear();
    // Resistance 128 < 228: bribed - h 128 -> 102, f 128 -> 140, $10 paid.
    all[civ].attitude_hostility[G] = 128;
    all[civ].attitude_fear[G] = 128;
    all[civ].attitude_crime[G] = 0;
    run();
    EXPECT_EQ(static_cast<int>(all[civ].attitude_hostility[G]), 102);
    EXPECT_EQ(static_cast<int>(all[civ].attitude_fear[G]), 140);
    EXPECT_EQ(w.gangs()[G].ledger.purchases_paid - paid0, 10);
}

// The projectile producers (0x4D3290 SmashUp / 0x4D3AB0 Torch):
// SmashUp bit2 SET strikes the site directly (vt+0xD0(3) = 0x524820,
// @0x4D35C4) AND plants a resting kind-1 incendiary (@0x4D360D); SmashUp
// bit2 CLEAR pushes the Throw goal (@0x4D37FC, kind 1 armed) and Torch bit2
// CLEAR the molotov one (@0x4D4229, kind 0) - each order completes at the
// frame-8 release with its projectile IN FLIGHT (0x721AC0 targeted).
GOC_TEST(violence_projectile_producers_ord20) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all =
        const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& mv = w.movement();
    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    std::vector<goc::core::Cell*> sites;
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.works_weeks > 0) continue;
        if (c.fine_col % 5 == 2 && c.fine_row % 5 == 2) continue;
        sites.push_back(&c);
        if (sites.size() == 3) break;
    }
    EXPECT_EQ(sites.size(), 3u);
    if (sites.size() != 3) return;
    const auto run = [&](goc::core::OrderKind k, goc::core::Cell& t,
                         std::uint8_t flags) {
        bool placed = false;
        for (int r = 1; r <= 4 && !placed; ++r)
            for (int dy = -r; dy <= r && !placed; ++dy)
                for (int dx = -r; dx <= r && !placed; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (!mv.walkable(t.fine_col + dx, t.fine_row + dy)) continue;
                    all[thug].fine_col = static_cast<std::uint16_t>(t.fine_col + dx);
                    all[thug].fine_row = static_cast<std::uint16_t>(t.fine_row + dy);
                    placed = true;
                }
        EXPECT(placed);
        w.fire().projectiles_mutable().clear();
        goc::core::Order o;
        o.kind = k;
        o.flags = flags;
        o.dest_col = t.fine_col;
        o.dest_row = t.fine_row;
        w.orders().clear(thug);
        w.orders().assign(thug, o);
        for (int i = 0; i < 2000 && w.orders().queue(thug)->has_current(); ++i)
            w.debug_run_ticks(1);
        EXPECT(!w.orders().queue(thug)->has_current());
    };
    using OK = goc::core::OrderKind;
    // SmashUp, bit2 SET: the direct strike + the resting incendiary.
    const int ev0 = w.fire().stats().events;
    run(OK::SmashUpBusiness, *sites[0], goc::core::kOrderAreaSmall);
    EXPECT(w.fire().stats().events >= ev0 + 1);   // vt+0xD0(3) at once
    bool resting1 = false;
    for (const auto& p : w.fire().projectiles())
        if (p.kind == 1 && p.vel_x == 0 && p.vel_y == 0 &&
            p.col == sites[0]->fine_col && p.row == sites[0]->fine_row)
            resting1 = true;
    EXPECT(resting1);
    // SmashUp, bit2 CLEAR: a thrown, armed incendiary.
    const int ev1 = w.fire().stats().events;
    run(OK::SmashUpBusiness, *sites[1], 0);
    EXPECT_EQ(w.fire().stats().events, ev1);   // no direct strike
    bool flying1 = false;
    for (const auto& p : w.fire().projectiles())
        if (p.kind == 1 && p.armed && p.sprite == 11 &&
            (p.vel_x != 0 || p.vel_y != 0))
            flying1 = true;
    EXPECT(flying1);
    // Torch, bit2 CLEAR: a thrown molotov (record 10).
    run(OK::TorchBusiness, *sites[2], 0);
    bool flying0 = false;
    for (const auto& p : w.fire().projectiles())
        if (p.kind == 0 && p.armed && p.sprite == 10 &&
            (p.vel_x != 0 || p.vel_y != 0))
            flying0 = true;
    EXPECT(flying0);
    // The thrown molotov lands on the site and strikes it (fire kind 2).
    for (int i = 0; i < 300 && sites[2]->works_state == 0; ++i)
        w.debug_run_ticks(1);
    EXPECT_EQ(static_cast<int>(sites[2]->works_state), 2);
}