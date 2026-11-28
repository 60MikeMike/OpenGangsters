// (wave 46, 2026-11-27): BURN-DEATH-KILL - a man who burns to death books his death (lane
// E4's reduction.5 / H2). Retail sends Msg_Dead 0x480530 from the Die or the fall's end,
// never from a kill site: the class-31 Die 0x496FF0 L613-L614, the fall's end 0x5D2740 case 4
// L1712-L1713 (the base Die 0x5DB940 pushes the fall, goal 4; the hood 0x4C0150 and class 28
// 0x4C7700 reach it through 0x4633F0 / 0x6F84B0). The fall's end then files the type-6 death-book
// record 0x43AB60(this, 2) (L1715-L1716), which skips a person already on the book (0x43AB60
// L39-L46): a building-blast victim was booked at the ignition (0x524820 L386, cause kind != 1),
// so his later death files nothing new. The burning run's end is the Die (0x5D2740 case 9 ->
// vt+0x30). Nobody is credited there: the Die and the fall take no killer, 0x5DC080 keeps no
// igniter, and the gang+1232 HoF field has no in-play writer in the corpus.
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
#include "core/fire/fire_system.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::TelegramKind;
using goc::core::World;

namespace {

bool h2_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct H2Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers into the table members.
std::unique_ptr<H2Ctx> h2_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<H2Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

// A free hood (tag 29, a gang, no squad) on a street cell, or SIZE_MAX.
// He is moved onto the street cell of the first live person standing on one (as the pins).
std::size_t h2_street_hood(World& w, int not_gang = -1) {
    auto& all = w.entities_mutable().all_mutable();
    std::size_t h = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && h == SIZE_MAX; ++i) {
        const Entity& p = all[i];
        if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 29 &&
            p.gang >= 0 && p.gang < 4 && p.gang != not_gang && p.squad.empty() &&
            p.squad_leader1 == 0)
            h = i;
    }
    if (h == SIZE_MAX) return h;
    if (w.movement().walkable(all[h].fine_col, all[h].fine_row)) return h;
    for (const Entity& p : all) {
        if (&p == &all[h] || p.kind != EntityKind::Person || !p.alive || !p.on_map()) continue;
        if (!w.movement().walkable(p.fine_col, p.fine_row)) continue;
        all[h].fine_col = p.fine_col;
        all[h].fine_row = p.fine_row;
        return h;
    }
    return SIZE_MAX;
}

// The outdoor branch of 0x5DC080 (no door needed), the timer and step pinned so the test
// decides when the run ends.
bool h2_set_burning(World& w, Entity& who, std::uint8_t timer) {
    goc::core::BurnEnv be;
    be.grid = w.grid();
    goc::core::DefaultRng rng(0xB2u);
    if (!goc::core::set_on_fire(who, be, rng) || !who.burning) return false;
    who.burn_timer = timer;
    who.burn_dx = 0;
    who.burn_dy = 0;
    return true;
}

int h2_dead_events(World& w, std::size_t i) {
    int n = 0;
    for (const auto& ev : w.telegram_feed().raw())
        if (ev.kind == TelegramKind::Dead && ev.reporter_index1 == i + 1) ++n;
    return n;
}

const goc::core::DeathNote* h2_book(const World& w, std::size_t i) {
    for (const auto& n : w.telemetry().wk_death_book)
        if (n.index1 == i + 1) return &n;
    return nullptr;
}

std::int64_t h2_credit_total(const World& w) {
    std::int64_t s = 0;
    for (std::size_t g = 0; g < 4; ++g) s += w.hof_kills(g);
    return s;
}

}  // namespace

// A man whose burning run ends (0x5D2740 case 9: timer >= 100 -> his vt+0x30) is a death: one
// Msg_Dead (0x496FF0 L614 / the fall's end L1713), one type-6 record with cause 2 (0x43AB60(this,
// 2), L1716) and one kill counted, credited to nobody. Before the port tick_burning counted
// nothing: no record, no Msg_Dead, the corpse outside wk_kills.
GOC_TEST(h2_burnt_out_man_books_his_death_with_no_credit) {
    if (!h2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = h2_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t v = h2_street_hood(w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    w.orders().clear(v);
    EXPECT(h2_set_burning(w, all[v], 100));
    w.telegram_feed().raw().clear();
    const long long kills0 = w.telemetry().kills;
    const std::int64_t credit0 = h2_credit_total(w);
    w.debug_tick_orders();
    const goc::core::DeathNote* note = h2_book(w, v);
    std::printf("  #%zu burning %d action %u; kills %lld -> %lld, book %d cause %d, Msg_Dead %d, "
                "credit %lld -> %lld\n",
                v, all[v].burning ? 1 : 0, static_cast<unsigned>(all[v].action), kills0,
                w.telemetry().kills, note ? 1 : 0, note ? static_cast<int>(note->cause) : -1,
                h2_dead_events(w, v), static_cast<long long>(credit0),
                static_cast<long long>(h2_credit_total(w)));
    EXPECT(!all[v].burning);
    EXPECT(!all[v].alive);
    EXPECT_EQ(w.telemetry().kills, kills0 + 1);
    EXPECT(note != nullptr);
    EXPECT(note != nullptr && note->cause == 2);
    EXPECT_EQ(h2_dead_events(w, v), 1);
    EXPECT_EQ(h2_credit_total(w), credit0);   // the Die takes no killer
}

// A man set on fire by a building blast was booked at the ignition (0x524820 L386: 0x43AB60
// then vt+0x90 0x5DC080). Struck later (0x4E0220
// -> his Die, whose gate takes 0x20000000), he files no second record (0x43AB60 L39-L46), so the
// strike counts and credits him no second time; the Die's Msg_Dead is the only one he sends.
// A man lit on the street (0x7224D0, no record) and struck is booked by the strike as before.
// Before the port the strike booked the blast victim again: kills +1, the striker's gang +1.
GOC_TEST(h2_blast_lit_man_struck_later_counts_once) {
    if (!h2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = h2_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t v = h2_street_hood(w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    const std::size_t lit = h2_street_hood(w, all[v].gang);   // the street-lit contrast
    EXPECT(lit != SIZE_MAX);
    if (lit == SIZE_MAX) return;
    // A striker of a third gang (neither victim's), on each victim's cell in turn.
    std::size_t striker = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && striker == SIZE_MAX; ++i) {
        const Entity& p = all[i];
        if (i != v && i != lit && p.kind == EntityKind::Person && p.alive && p.on_map() &&
            p.raw_tag == 29 && p.gang >= 0 && p.gang < 4 && p.gang != all[v].gang &&
            p.gang != all[lit].gang && p.squad.empty() && p.squad_leader1 == 0)
            striker = i;
    }
    EXPECT(striker != SIZE_MAX);
    if (striker == SIZE_MAX) return;
    const auto strike = [&](std::size_t target) {
        all[striker].fine_col = all[target].fine_col;
        all[striker].fine_row = all[target].fine_row;
        all[striker].weapon = 9;
        Order k;
        k.kind = OrderKind::KillPerson;
        k.target_index1 = static_cast<std::uint32_t>(target) + 1;
        k.target_id = all[target].id;
        k.set_phase(goc::core::kOrderPhaseKillStrike);
        w.orders().clear(striker);
        w.orders().assign(striker, k);
        w.debug_tick_orders();
    };
    const std::size_t sg = static_cast<std::size_t>(all[striker].gang);
    // The blast victim: 0x5DC080 then the record (FireSystem's order, cause 0 = the bomb).
    w.orders().clear(v);
    EXPECT(h2_set_burning(w, all[v], 0));
    w.telemetry_mutable().count_kill(static_cast<std::uint32_t>(v) + 1, 0);
    w.telegram_feed().raw().clear();
    const long long kills0 = w.telemetry().kills;
    const std::int32_t sg0 = w.hof_kills(sg);
    strike(v);
    const goc::core::DeathNote* note = h2_book(w, v);
    std::size_t notes = 0;
    for (const auto& n : w.telemetry().wk_death_book) notes += n.index1 == v + 1 ? 1u : 0u;
    std::printf("  blast-lit #%zu burning %d alive %d; kills %lld -> %lld, striker g%zu credit "
                "%d -> %d, records %zu cause %d, Msg_Dead %d\n",
                v, all[v].burning ? 1 : 0, all[v].alive ? 1 : 0, kills0, w.telemetry().kills,
                sg, sg0, w.hof_kills(sg), notes, note ? static_cast<int>(note->cause) : -1,
                h2_dead_events(w, v));
    EXPECT(!all[v].burning);
    EXPECT_EQ(static_cast<unsigned>(all[v].action), 13u);
    EXPECT_EQ(w.telemetry().kills, kills0);
    EXPECT_EQ(w.hof_kills(sg), sg0);
    EXPECT_EQ(notes, 1u);
    EXPECT(note != nullptr && note->cause == 0);
    EXPECT_EQ(h2_dead_events(w, v), 1);
    // The street-lit man: no record at his ignition, so the strike books him (cause 2; no credit:
    // KILL-CREDIT, retail's +0x4D0 has no in-play writer.1).
    w.orders().clear(lit);
    EXPECT(h2_set_burning(w, all[lit], 0));
    w.telegram_feed().raw().clear();
    const long long kills1 = w.telemetry().kills;
    const std::int32_t sg1 = w.hof_kills(sg);
    strike(lit);
    const goc::core::DeathNote* note2 = h2_book(w, lit);
    std::printf("  street-lit #%zu burning %d; kills %lld -> %lld, credit %d -> %d, cause %d, "
                "Msg_Dead %d\n",
                lit, all[lit].burning ? 1 : 0, kills1, w.telemetry().kills, sg1,
                w.hof_kills(sg), note2 ? static_cast<int>(note2->cause) : -1,
                h2_dead_events(w, lit));
    EXPECT(!all[lit].burning);
    EXPECT_EQ(w.telemetry().kills, kills1 + 1);
    EXPECT_EQ(w.hof_kills(sg), sg1);
    EXPECT(note2 != nullptr && note2->cause == 2);
    EXPECT_EQ(h2_dead_events(w, lit), 1);
}

// A building blast books its victims (0x43AB60, cause kind != 1) and sets them on fire, but sends
// no Msg_Dead (0x524820 has no 0x480530 call; the callers of 0x409070 are 0x496FF0, 0x5D2740,
// 0x6D9C20 and 0x6F22D0). The victim's Msg_Dead comes with his Die: when his run ends he sends
// it, and is neither counted nor recorded a second time. Before the port the blast sent Msg_Dead
// at the ignition and the run's end sent nothing.
GOC_TEST(h2_blast_victim_sends_msg_dead_at_his_death_not_the_ignition) {
    if (!h2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = h2_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    auto& all = w.entities_mutable().all_mutable();
    // A business master (type 3 / 9) with nobody of rank on it, and a free hood moved inside.
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (c.master_col == 0xFFFF && c.master_row == 0xFFFF && (c.type == 3 || c.type == 9) &&
            c.works_state == 0 && c.is_business()) {
            bool busy = false;
            for (const Entity& p : all)
                if (p.kind == EntityKind::Person && p.on_map() && p.fine_col == c.fine_col &&
                    p.fine_row == c.fine_row)
                    busy = true;
            if (!busy) {
                shop = &c;
                break;
            }
        }
    EXPECT(shop != nullptr);
    if (!shop) return;
    const std::size_t v = h2_street_hood(w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    w.orders().clear(v);
    all[v].fine_col = shop->fine_col;
    all[v].fine_row = shop->fine_row;
    all[v].stealth = 0;   // a hood's blast defence is his Stealth: 0 < skill + power
    goc::core::FireContext fc;
    fc.grid = grid;
    fc.entities = &w.entities_mutable();
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    fc.telemetry = &w.telemetry_mutable();
    fc.telegrams = &w.telegram_feed();
    fc.movement = &w.movement();
    fc.civilians = &w.civilians();   // the door point of 0x5DC080's indoor branch
    std::vector<std::uint32_t> fallen;
    fc.fallen = &fallen;
    w.telegram_feed().raw().clear();
    const long long kills0 = w.telemetry().kills;
    goc::core::DefaultRng rng(0x4B2u);
    w.fire().cell_violence_event(fc, shop->fine_col, shop->fine_row, /*bomb*/ 1, 0, rng);
    const goc::core::DeathNote* note = h2_book(w, v);
    const int at_blast = h2_dead_events(w, v);
    std::printf("  #%zu in (%u,%u): burning %d alive %d after the bomb; kills %lld -> %lld, "
                "record %d cause %d, Msg_Dead at the blast %d\n",
                v, shop->fine_col, shop->fine_row, all[v].burning ? 1 : 0,
                all[v].alive ? 1 : 0, kills0, w.telemetry().kills, note ? 1 : 0,
                note ? static_cast<int>(note->cause) : -1, at_blast);
    EXPECT(!all[v].alive);
    EXPECT(all[v].burning);   // out of the door, running
    EXPECT(w.telemetry().kills > kills0);   // he (and anyone else on the footprint) counted
    const long long kills1 = w.telemetry().kills;
    EXPECT(note != nullptr && note->cause == 0);
    EXPECT_EQ(at_blast, 0);
    if (!all[v].burning) return;
    // His death: the run's end (0x5D2740 case 9, timer >= 100).
    all[v].burn_timer = 100;
    w.debug_tick_orders();
    std::size_t notes = 0;
    for (const auto& n : w.telemetry().wk_death_book) notes += n.index1 == v + 1 ? 1u : 0u;
    std::printf("  at his death: burning %d action %u; kills %lld, records %zu, Msg_Dead %d\n",
                all[v].burning ? 1 : 0, static_cast<unsigned>(all[v].action),
                w.telemetry().kills, notes, h2_dead_events(w, v));
    EXPECT(!all[v].burning);
    EXPECT_EQ(w.telemetry().kills, kills1);   // his death counts him no second time
    EXPECT_EQ(notes, 1u);
    EXPECT_EQ(h2_dead_events(w, v), 1);
}

// The street bomb's walk (0x722610 -> vt+0x30, the base Die 0x5DB940) starts a fall (goal 4);
// its end (0x5D2740 case 4) books the death: Msg_Dead (L1712-L1713) and the record 0x43AB60(this,
// 2) (L1715-L1716). On the animSet-12 arm (L892-L915) Msg_Dead alone. Before the port the fall's
// end booked nothing.
GOC_TEST(h2_fall_end_books_the_death) {
    if (!h2_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = h2_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const std::size_t v = h2_street_hood(w);
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    const std::size_t v12 = h2_street_hood(w, all[v].gang);
    EXPECT(v12 != SIZE_MAX);
    if (v12 == SIZE_MAX) return;
    w.orders().clear(v);
    w.orders().clear(v12);
    all[v12].anim_set = 12;
    goc::core::DefaultRng rng(0xFA11u);
    EXPECT(goc::core::person_die_drift(all[v], w.grid(), 0, 0, rng));
    EXPECT(goc::core::person_die_drift(all[v12], w.grid(), 0, 0, rng));
    w.telegram_feed().raw().clear();
    const long long kills0 = w.telemetry().kills;
    const std::int64_t credit0 = h2_credit_total(w);
    int t = 0;
    for (; t < 2 * goc::core::kFallFrames && (all[v].falling || all[v12].falling); ++t)
        w.debug_tick_orders();
    const goc::core::DeathNote* note = h2_book(w, v);
    std::printf("  #%zu / #%zu (animSet 12) fell in %d ticks: falling %d %d; kills %lld -> "
                "%lld, record %d (cause %d) / %d, Msg_Dead %d %d\n",
                v, v12, t, all[v].falling ? 1 : 0, all[v12].falling ? 1 : 0, kills0,
                w.telemetry().kills, note ? 1 : 0, note ? static_cast<int>(note->cause) : -1,
                h2_book(w, v12) ? 1 : 0, h2_dead_events(w, v), h2_dead_events(w, v12));
    EXPECT(!all[v].falling && !all[v12].falling);
    EXPECT_EQ(w.telemetry().kills, kills0 + 2);
    EXPECT(note != nullptr && note->cause == 2);
    EXPECT(h2_book(w, v12) == nullptr);
    EXPECT_EQ(h2_dead_events(w, v), 1);
    EXPECT_EQ(h2_dead_events(w, v12), 1);
    EXPECT_EQ(h2_credit_total(w), credit0);
}
