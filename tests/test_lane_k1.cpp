// (wave 47, 2026-11-27): KILL-CREDIT - match retail (the user's ruling, from the read,
//).
//  1. No kill credit: the gang command's +0x4D0 (+1232, the Hall of Fame kills) has no in-play writer
//     (ctor 0x6CAB20 @0x6CB39D, the stream loads 0x4474A0 @0x44770D / 0x6CCD60 @0x6CCF61, the HoF read
//     0x667DA0 @0x6680A4), so World::hof_kills is the authored base all game.
//  2. The combat +33 is the gunfire kill's alone: 0x6F22D0 case 3 phase 3 (@0x6F2B76-@0x6F2BF6) books
//     0x40524A(shooter +0x84 & 0x1F, 33) on the victim's command when the victim's +0x24 & 0x38000000 is
//     clear, his class byte is 29 / 28 / 31 / 27 / 26 and his +0x74 is set - the command's own slot
//     too. The entry fight 0x665A90, the strike 0x4E0220 and the blast 0x524820 book nothing.
//  3. The captive kill 0x4A7D90 runs 0x6D3E70(captor gang, 64) on the captive's command: vt+0x6C
//     (0x5A2B10, the person's +0x18[g] add) over the command's people, not the command's own book.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::GangDef;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool k1_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct K1Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers into the table members.
std::unique_ptr<K1Ctx> k1_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<K1Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

std::vector<GangDef>& k1_gangs(World& w) { return const_cast<std::vector<GangDef>&>(w.gangs()); }

// A live, free gang hood (tag 29, no squad) of a gang other than `not_gang`, skipping `skip`.
std::size_t k1_hood(World& w, std::size_t skip = SIZE_MAX, int not_gang = -2, int gang = -2) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (i == skip) continue;
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29) continue;
        if (e.gang < 0 || e.gang > 3 || e.gang == not_gang) continue;
        if (gang != -2 && e.gang != gang) continue;
        if (!e.squad.empty() || e.squad_leader1 != 0) continue;
        return i;
    }
    return SIZE_MAX;
}

bool k1_place_near(World& w, std::size_t i, int c, int r) {
    auto& all = w.entities_mutable().all_mutable();
    auto& mv = w.movement();
    for (int radius = 0; radius <= 4; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!mv.walkable(c + dx, r + dy)) continue;
                all[i].fine_col = static_cast<std::uint16_t>(c + dx);
                all[i].fine_row = static_cast<std::uint16_t>(r + dy);
                all[i].sub_x = 48;
                all[i].sub_y = 48;
                return true;
            }
    return false;
}

std::int64_t k1_hof_total(const World& w) {
    std::int64_t s = 0;
    for (std::size_t g = 0; g < 4; ++g) s += w.hof_kills(g);
    return s;
}

// A street Shoot (the hood's goal 3, 0x6F22D0) from `atk` on `vic`, one order tick at a time, until
// the victim falls or the budget runs out. The victim holds still (his queue cleared each tick);
// the shooter is a crack shot with a pistol. Returns whether the victim died by the shot.
bool k1_shoot_dead(World& w, std::size_t atk, std::size_t vic) {
    auto& all = w.entities_mutable().all_mutable();
    if (!k1_place_near(w, atk, 60, 60)) return false;
    if (!k1_place_near(w, vic, all[atk].fine_col + 2, all[atk].fine_row)) return false;
    all[atk].firearms = 255;
    all[atk].weapon = 9;
    all[vic].stealth = 0;
    w.orders().clear(atk);
    for (int t = 0; t < 4000 && all[vic].alive && all[atk].alive; ++t) {
        w.orders().clear(vic);
        const auto* q = w.orders().queue(atk);
        if (!q || !q->has_current()) {
            Order o;
            o.kind = OrderKind::Shoot;
            o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
            o.target_id = all[vic].id;
            w.orders().assign(atk, o);
        }
        w.debug_tick_orders();
    }
    return !all[vic].alive && all[atk].alive;
}

}  // namespace

// The Hall of Fame kills read the authored +1232 base (Scene1: 0 for every gang) and no kill moves
// them: a street shooting, an indoor strike and a captive kill below. Before the port each credited
// the killer's gang (W19-3).
GOC_TEST(k1_hof_kills_hold_the_authored_base) {
    if (!k1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = k1_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::int64_t base = k1_hof_total(w);
    EXPECT_EQ(base, 0);
    // The gunfire kill.
    const std::size_t atk = k1_hood(w);
    EXPECT(atk != SIZE_MAX);
    if (atk == SIZE_MAX) return;
    const std::size_t vic = k1_hood(w, atk, all[atk].gang);
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    const bool shot = k1_shoot_dead(w, atk, vic);
    // The strike (0x4E0220): a striker on the target's cell at the strike phase (as the pin).
    const std::size_t striker = k1_hood(w, atk, -2, all[atk].gang);
    const std::size_t target = k1_hood(w, vic, all[atk].gang);
    bool struck = false;
    if (striker != SIZE_MAX && target != SIZE_MAX && striker != atk) {
        all[striker].fine_col = all[target].fine_col;
        all[striker].fine_row = all[target].fine_row;
        all[striker].weapon = 9;
        w.orders().clear(target);
        Order k;
        k.kind = OrderKind::KillPerson;
        k.target_index1 = static_cast<std::uint32_t>(target) + 1;
        k.target_id = all[target].id;
        k.set_phase(goc::core::kOrderPhaseKillStrike);
        w.orders().clear(striker);
        w.orders().assign(striker, k);
        w.debug_tick_orders();
        struck = !all[target].alive;
    }
    // The captive kill (0x4A7D90).
    std::uint32_t captive1 = 0;
    for (std::size_t i = 0; i < all.size() && !captive1; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang >= 0 && e.gang < 4 &&
            e.gang != all[atk].gang && e.raw_tag == 29 && i != vic && i != target)
            captive1 = static_cast<std::uint32_t>(i) + 1;
    }
    bool killed = false;
    if (captive1) {
        all[captive1 - 1].arrested = true;
        goc::core::Abduction ab;
        ab.captor_index1 = static_cast<std::uint32_t>(atk) + 1;
        ab.captive_index1 = captive1;
        w.orders().abductions_mutable().push_back(ab);
        killed = w.set_prisoner_action(w.orders().abductions().size() - 1,
                                       goc::core::kPrisonerKill,
                                       static_cast<std::size_t>(all[atk].gang));
        killed = killed && !all[captive1 - 1].alive;
    }
    std::printf("  base %lld; shot %d struck %d captive killed %d; hof total %lld\n",
                static_cast<long long>(base), shot ? 1 : 0, struck ? 1 : 0, killed ? 1 : 0,
                static_cast<long long>(k1_hof_total(w)));
    EXPECT(shot);
    EXPECT(struck);
    EXPECT(killed);
    EXPECT_EQ(k1_hof_total(w), base);
}

// The gunfire kill books +33 on the victim's command toward the shooter's gang (0x6F22D0 @0x6F2BE1,
// add then floor 106): a class-29 hood, an own-gang kill on the command's own slot (gang_hostility_direct
// skipped it), and nothing for a class-30 victim or a runtime hire of class 25 (the old gate took
// raw tags 26..31 and source_section 0xFF).
GOC_TEST(k1_gunfire_kill_books_33_on_retail_gate) {
    if (!k1_install()) { std::printf("  (skipped: no install)\n"); return; }
    struct Leg {
        const char* name;
        bool own;          // shooter of the victim's gang
        int tag;           // victim class (-1 = keep 29)
        bool hire;         // victim source_section 0xFF
        int want;          // expected book change
    };
    static const Leg kLegs[] = {
        {"hood (29)", false, -1, false, 33},
        {"own-gang hood", true, -1, false, 33},
        {"class 30", false, 30, false, 0},
        {"hire of class 25", false, 25, true, 0},
    };
    for (const Leg& leg : kLegs) {
        auto ctx = k1_scene1();
        EXPECT(ctx != nullptr);
        if (!ctx) return;
        World& w = ctx->w;
        auto& all = w.entities_mutable().all_mutable();
        const std::size_t atk = k1_hood(w);
        EXPECT(atk != SIZE_MAX);
        if (atk == SIZE_MAX) return;
        const int ag = all[atk].gang;
        const std::size_t vic =
            leg.own ? k1_hood(w, atk, -2, ag) : k1_hood(w, atk, ag);
        EXPECT(vic != SIZE_MAX);
        if (vic == SIZE_MAX) return;
        if (leg.tag >= 0) all[vic].raw_tag = static_cast<std::uint8_t>(leg.tag);
        if (leg.hire) all[vic].source_section = 0xFF;
        const int vg = all[vic].gang;
        auto& gs = k1_gangs(w);
        gs[static_cast<std::size_t>(vg)].hostility[static_cast<std::size_t>(ag)] = 120;
        const bool dead = k1_shoot_dead(w, atk, vic);
        const int after = gs[static_cast<std::size_t>(vg)].hostility[static_cast<std::size_t>(ag)];
        std::printf("  %s: g%d #%zu shot g%d #%zu dead %d; book g%d[g%d] 120 -> %d\n", leg.name, ag,
                    atk, vg, vic, dead ? 1 : 0, vg, ag, after);
        EXPECT(dead);
        EXPECT_EQ(after, 120 + leg.want);
    }
}

// Neither the strike (0x4E0220) nor the captive kill (0x4A7D90) books on the victim's command book.
// The captive kill's +64 lands on his command's people instead (0x6D3E70 -> each man's vt+0x6C
// 0x5A2B10, +0x18[captor] saturating at 255): the bill's list people (a live member with a wage),
// not the boss (wage 0, on no list), not the dead captive, not another gang's men.
GOC_TEST(k1_strike_and_captive_kill_book_no_gang_book) {
    if (!k1_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = k1_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    auto& gs = k1_gangs(w);
    // The strike.
    const std::size_t striker = k1_hood(w);
    EXPECT(striker != SIZE_MAX);
    if (striker == SIZE_MAX) return;
    const int sg = all[striker].gang;
    const std::size_t target = k1_hood(w, striker, sg);
    EXPECT(target != SIZE_MAX);
    if (target == SIZE_MAX) return;
    const int tg = all[target].gang;
    gs[static_cast<std::size_t>(tg)].hostility[static_cast<std::size_t>(sg)] = 120;
    all[striker].fine_col = all[target].fine_col;
    all[striker].fine_row = all[target].fine_row;
    all[striker].weapon = 9;
    w.orders().clear(target);
    Order k;
    k.kind = OrderKind::KillPerson;
    k.target_index1 = static_cast<std::uint32_t>(target) + 1;
    k.target_id = all[target].id;
    k.set_phase(goc::core::kOrderPhaseKillStrike);
    w.orders().clear(striker);
    w.orders().assign(striker, k);
    w.debug_tick_orders();
    const int strike_book = gs[static_cast<std::size_t>(tg)].hostility[static_cast<std::size_t>(sg)];
    std::printf("  strike: g%d #%zu on g%d #%zu dead %d; book 120 -> %d\n", sg, striker, tg, target,
                all[target].alive ? 0 : 1, strike_book);
    EXPECT(!all[target].alive);
    EXPECT_EQ(strike_book, 120);
    // The captive kill: captor gang sg, a hood of gang tg held.
    const std::size_t cap = k1_hood(w, target, -2, tg);
    EXPECT(cap != SIZE_MAX);
    if (cap == SIZE_MAX) return;
    all[cap].arrested = true;
    // One list man near the cap, the rest as authored.
    std::size_t near_cap = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && near_cap == SIZE_MAX; ++i)
        if (i != cap && all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == tg &&
            all[i].wage > 0)
            near_cap = i;
    EXPECT(near_cap != SIZE_MAX);
    if (near_cap == SIZE_MAX) return;
    all[near_cap].attitude_hostility[static_cast<std::size_t>(sg)] = 230;
    std::vector<std::uint8_t> before(all.size());
    for (std::size_t i = 0; i < all.size(); ++i)
        before[i] = all[i].attitude_hostility[static_cast<std::size_t>(sg)];
    gs[static_cast<std::size_t>(tg)].hostility[static_cast<std::size_t>(sg)] = 120;
    goc::core::Abduction ab;
    ab.captor_index1 = static_cast<std::uint32_t>(striker) + 1;
    ab.captive_index1 = static_cast<std::uint32_t>(cap) + 1;
    w.orders().abductions_mutable().push_back(ab);
    EXPECT(w.set_prisoner_action(w.orders().abductions().size() - 1, goc::core::kPrisonerKill,
                                 static_cast<std::size_t>(sg)));
    EXPECT(!all[cap].alive);
    const int cap_book = gs[static_cast<std::size_t>(tg)].hostility[static_cast<std::size_t>(sg)];
    int raised = 0, wrong = 0, boss_moved = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        const int d = static_cast<int>(e.attitude_hostility[static_cast<std::size_t>(sg)]) -
                      static_cast<int>(before[i]);
        const bool listed = i != cap && e.kind == EntityKind::Person && e.alive && e.gang == tg &&
                            e.wage > 0 &&
                            ((e.raw_tag >= 26 && e.raw_tag <= 31) || e.source_section == 0xFF);
        const int want = listed ? std::min(255, before[i] + 64) - before[i] : 0;
        if (listed && d > 0) ++raised;
        if (d != want) ++wrong;
        if (e.gang == tg && e.raw_tag == 31 && d != 0) ++boss_moved;
    }
    std::printf("  captive: g%d killed g%d #%zu; book 120 -> %d; people raised %d, wrong %d, boss "
                "moved %d; the man at 230 -> %u\n",
                sg, tg, cap, cap_book, raised, wrong, boss_moved,
                static_cast<unsigned>(all[near_cap].attitude_hostility[static_cast<std::size_t>(sg)]));
    EXPECT_EQ(cap_book, 120);
    EXPECT(raised > 0);
    EXPECT_EQ(wrong, 0);
    EXPECT_EQ(boss_moved, 0);
    EXPECT_EQ(static_cast<int>(all[near_cap].attitude_hostility[static_cast<std::size_t>(sg)]), 255);
}
