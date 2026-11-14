// Partial-effect settlement probe — the contract tests for every
// executor the probe FIXED (wave-16
// postscript carries the full per-executor table): an order that ends with
// LESS than its promised effect must push failure feedback (the tick watch
// converts a plain-fail into the retail Msg_OrderFailed telegram "%s order
// failed." 0x481290; reasoned refusals stay the retail voice surface and
// suppress the false "completed") — never complete as plain success.
// Faithful plain-completions (collect-short backlog, recruit under-quota,
// export case-granularity, raid zero-loot, tail target-lost, kidnap
// as-modeled ransom) are deliberately NOT asserted against — retail
// genuinely reports plain completion there.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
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

std::size_t find_gangster(const goc::core::World& w) {
    const auto& all = w.entities().all();
    for (int tag : {29, 28, 27, 26, 31})
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
                all[i].raw_tag == tag)
                return i;
    return SIZE_MAX;
}

bool park_near(goc::core::World& w, std::size_t ent, int tc, int tr) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& mv = w.movement();
    for (int r = 1; r <= 5; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(tc + dx, tr + dy)) {
                    all[ent].fine_col = static_cast<std::uint16_t>(tc + dx);
                    all[ent].fine_row = static_cast<std::uint16_t>(tr + dy);
                    return true;
                }
            }
    return false;
}

// Run the order to completion, recording the feedback reasons it pushed for
// this entity (the surface the tick watch converts to telegrams).
struct FeedbackWatch {
    bool plain_fail = false;    // reason 0 -> Msg_OrderFailed telegram
    bool reasoned = false;      // reason < 0 -> the refusal voice
    int last_reason = 1;        // 1 = none seen
};
FeedbackWatch run_order_watched(goc::core::World& w, std::size_t ent,
                                const goc::core::Order& o,
                                int max_ticks = 3000) {
    FeedbackWatch fw;
    w.orders().clear(ent);
    w.orders().assign(ent, o);
    for (int t = 0; t < max_ticks && w.orders().queue(ent)->has_current();
         ++t) {
        w.debug_run_ticks(1);
        for (const auto& fb : w.orders().feedback()) {
            if (fb.entity_index != ent || fb.kind != o.kind) continue;
            if (fb.reason == goc::core::kRefusalNone) fw.plain_fail = true;
            else fw.reasoned = true;
            fw.last_reason = fb.reason;
        }
    }
    return fw;
}

goc::core::Cell* civilian_master(goc::core::World& w) {
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (c.type != 3 || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.premises) continue;
        if (c.closed_weeks != 0) continue;
        return &c;
    }
    return nullptr;
}

}  // namespace

// Extort refused at the target (resistance roll) -> Msg_OrderFailed, never a
// plain "completed" (retail: the 0x4DD9C0 interaction's own fail arms).
GOC_TEST(partial_extort_refusal_messages) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    goc::core::Cell* biz = civilian_master(*w);
    EXPECT(biz != nullptr);
    if (!biz) return;
    const int g = all[thug].gang;
    // Force the refusal: hostile occupier, weak extorter (resistance
    // (255-0+256)>>1 = 255 >= intimidation 1 + 108).
    biz->occ_hostility[g] = 255;
    biz->occ_fear[g] = 0;
    all[thug].intimidation = 1;
    EXPECT(park_near(*w, thug, biz->fine_col, biz->fine_row));
    goc::core::Order o;
    o.kind = goc::core::OrderKind::ExtortBusiness;
    o.dest_col = biz->fine_col;
    o.dest_row = biz->fine_row;
    const FeedbackWatch fw = run_order_watched(*w, thug, o);
    EXPECT(fw.plain_fail);
    EXPECT_EQ(static_cast<int>(biz->racket_gang), -1);   // nothing flipped
}

// Collect with nothing to serve (racket lost mid-walk) -> Msg_OrderFailed
// unconditionally (the old flags-5&7 gate completed a player sweep as plain
// success).
GOC_TEST(partial_collect_zero_served_messages) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    goc::core::Cell* biz = civilian_master(*w);
    EXPECT(biz != nullptr);
    if (!biz) return;
    // No racket anywhere on the block: the sweep has nothing to serve.
    goc::core::Order o;
    o.kind = goc::core::OrderKind::CollectProtection;
    o.flags = 0;   // the player-book shape (no report/auto bits)
    o.dest_col = biz->fine_col;
    o.dest_row = biz->fine_row;
    const FeedbackWatch fw = run_order_watched(*w, thug, o, 200);
    EXPECT(fw.plain_fail);
}

// Kill: a target LOST to the map (custody) fails; a DEAD target completes
// honestly (the retail ph1 target-lost split, 0x4D6E40).
GOC_TEST(partial_kill_target_gone_split) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    // A civilian target.
    std::size_t vic = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang < 0 && all[i].raw_tag >= 5 && all[i].raw_tag <= 14) {
            vic = i;
            break;
        }
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
    o.target_id = all[vic].id;
    // (a) custody = alive but off the map -> FAILED.
    all[vic].custody = true;
    FeedbackWatch fw = run_order_watched(*w, thug, o, 100);
    EXPECT(fw.plain_fail);
    // (b) dead -> completes with NO failure line (the goal is met).
    all[vic].custody = false;
    all[vic].alive = false;
    fw = run_order_watched(*w, thug, o, 100);
    EXPECT(!fw.plain_fail && !fw.reasoned);
}

// Assault / Intimidate / Bribe: target-invalid arms fail (retail 0x4D6060 /
// 0x4D1200 default / 0x4D0060 default all carry failure wires).
GOC_TEST(partial_person_verbs_target_gone_fail) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    std::size_t vic = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang < 0 && all[i].raw_tag >= 5 && all[i].raw_tag <= 14) {
            vic = i;
            break;
        }
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    all[vic].custody = true;   // alive, off the map
    for (const auto kind : {goc::core::OrderKind::AssaultPerson,
                            goc::core::OrderKind::IntimidatePerson,
                            goc::core::OrderKind::BribePerson}) {
        goc::core::Order o;
        o.kind = kind;
        o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
        o.target_id = all[vic].id;
        const FeedbackWatch fw = run_order_watched(*w, thug, o, 100);
        EXPECT(fw.plain_fail);
    }
    all[vic].custody = false;
}

// Raid / Smash-up on a target that stopped being a business (demolished
// mid-walk / a misbooked road cell) -> Msg_OrderFailed (retail 0x4D2250 /
// 0x4D3290 wires), never a plain "completed".
GOC_TEST(partial_sabotage_class_breach_fails) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    // A road cell can never be raided: the class gate fires at dispatch.
    const goc::core::Entity& e = w->entities().all()[thug];
    for (const auto kind : {goc::core::OrderKind::Raid,
                            goc::core::OrderKind::SmashUpBusiness}) {
        goc::core::Order o;
        o.kind = kind;
        o.dest_col = e.fine_col;   // the thug's own street cell
        o.dest_row = e.fine_row;
        const FeedbackWatch fw = run_order_watched(*w, thug, o, 100);
        EXPECT(fw.plain_fail);
    }
}

// Set Up Business: the funds gate voices the retail -7 refusal (reasoned,
// suppressing the completed line); a site that refuses the build fails
// plainly. Run Business on a cell we do not run fails plainly (0x4CC070).
GOC_TEST(partial_setup_and_run_settle_failures_message) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    goc::core::Cell* biz = civilian_master(*w);
    EXPECT(biz != nullptr);
    if (!biz) return;

    // (a) SetUp with money above the treasury -> reasoned -7.
    w->debug_set_gang_cash(static_cast<std::size_t>(g), 10);
    EXPECT(park_near(*w, thug, biz->fine_col, biz->fine_row));
    goc::core::Order su;
    su.kind = goc::core::OrderKind::SetUpBusiness;
    su.dest_col = biz->fine_col;
    su.dest_row = biz->fine_row;
    su.setup_mode = 2;   // illegal convert on the front
    su.bkind = 3;
    su.money = 500;
    FeedbackWatch fw = run_order_watched(*w, thug, su);
    EXPECT(fw.reasoned);
    EXPECT_EQ(fw.last_reason, goc::core::kRefusalNotEnoughMoney);
    EXPECT(!biz->premises);   // nothing installed

    // (b) SetUp whose site refuses the build (the front ALREADY hosts a
    // premises — install_premises' has_value gate).
    w->debug_set_gang_cash(static_cast<std::size_t>(g), 50000);
    EXPECT(w->install_premises(biz->fine_col, biz->fine_row, 3, g, 500));
    goc::core::Order su2 = su;   // same destination, the occupied front
    fw = run_order_watched(*w, thug, su2);
    EXPECT(fw.plain_fail);
    EXPECT(w->remove_premises(biz->fine_col, biz->fine_row));

    // (c) Run Business on a business we do NOT run -> plain fail.
    goc::core::Order rb;
    rb.kind = goc::core::OrderKind::RunBusiness;
    rb.dest_col = biz->fine_col;
    rb.dest_row = biz->fine_row;
    fw = run_order_watched(*w, thug, rb);
    EXPECT(fw.plain_fail);
    EXPECT_EQ(biz->runner_entity, 0u);
}

// The politics family's no-effect arms message: BribeOfficial with no live
// case (plain fail) / cash short (-7); EmployPolice with no officer (plain,
//); Audit
// partial payment (-7, tax stays due); RunForOffice blocks short (plain).
GOC_TEST(partial_politics_no_effect_arms_message) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = w->entities().all()[thug].gang;
    const auto gs = static_cast<std::size_t>(g);

    // (a) BribeOfficial, funds fine, NO live case -> plain fail.
    w->debug_set_gang_cash(gs, 50000);
    goc::core::Order bo;
    bo.kind = goc::core::OrderKind::BribeOfficial;
    FeedbackWatch fw = run_order_watched(*w, thug, bo, 50);
    EXPECT(fw.plain_fail);

    // (b) BribeOfficial cash short -> reasoned -7.
    w->debug_set_gang_cash(gs, 1);
    fw = run_order_watched(*w, thug, bo, 50);
    EXPECT(fw.reasoned);
    EXPECT_EQ(fw.last_reason, goc::core::kRefusalNotEnoughMoney);

    // (c) EmployPolice without a police officer target -> plain fail.
    // Re-pin: the order names an officer and moves no money (the
    // weekly retainer pays), so there is no cash-short -7 arm any more.
    goc::core::Order ep;
    ep.kind = goc::core::OrderKind::EmployPolice;
    fw = run_order_watched(*w, thug, ep, 50);
    EXPECT(fw.plain_fail);

    // (d) Audit with tax due beyond the treasury -> pays what it can,
    // voices -7, the remainder stays due.
    w->politics().tax_due[gs] = 5000;
    w->debug_set_gang_cash(gs, 100);
    goc::core::Order au;
    au.kind = goc::core::OrderKind::Audit;
    fw = run_order_watched(*w, thug, au, 50);
    EXPECT(fw.reasoned);
    EXPECT(w->politics().tax_due[gs] == 4900);
    EXPECT(w->gangs()[gs].cash == 0);

    // (e) RunForOffice without the 100-block base -> plain fail, no
    // campaign, no entry fee taken.
    w->debug_set_gang_cash(gs, 50000);
    goc::core::Order ro;
    ro.kind = goc::core::OrderKind::RunForOffice;
    fw = run_order_watched(*w, thug, ro, 50);
    EXPECT(fw.plain_fail);
    EXPECT(!w->politics().campaigning[gs]);
    EXPECT(w->gangs()[gs].cash == 50000);
}

// Guard: an unreachable post reports instead of completing (retail 0x4CBD00
// wire). Explore: a scout sealed at its start reports (zero coverage is
// never a "completed" scout). Both need a fully sealed cell (no walkable
// ring within 2) — scan for one; skip the arm when the scene has none.
GOC_TEST(partial_guard_and_explore_unreachable_message) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    auto& mv = w->movement();
    // A cell whose whole r<=2 neighbourhood is unwalkable.
    int sc = -1, sr = -1;
    const auto& grid = *w->grid();
    for (std::uint32_t r = 2; r < grid.fine_height() - 2 && sc < 0; ++r)
        for (std::uint32_t c = 2; c < grid.fine_width() - 2 && sc < 0; ++c) {
            bool sealed = true;
            for (int dy = -2; dy <= 2 && sealed; ++dy)
                for (int dx = -2; dx <= 2 && sealed; ++dx)
                    if (mv.walkable(static_cast<int>(c) + dx,
                                    static_cast<int>(r) + dy))
                        sealed = false;
            if (sealed) { sc = static_cast<int>(c); sr = static_cast<int>(r); }
        }
    if (sc < 0) {
        std::printf("  (no fully-sealed cell in Scene1 - arm not testable "
                    "here; the guard no-route arm still covers)\n");
    } else {
        goc::core::Order gd;
        gd.kind = goc::core::OrderKind::GuardLocation;
        gd.dest_col = static_cast<std::uint16_t>(sc);
        gd.dest_row = static_cast<std::uint16_t>(sr);
        FeedbackWatch fw = run_order_watched(*w, thug, gd, 100);
        EXPECT(fw.plain_fail);
        // Explore sealed START: park the scout ON the sealed cell.
        all[thug].fine_col = static_cast<std::uint16_t>(sc);
        all[thug].fine_row = static_cast<std::uint16_t>(sr);
        goc::core::Order ex;
        ex.kind = goc::core::OrderKind::Explore;
        ex.dest_col = static_cast<std::uint16_t>(sc);
        ex.dest_row = static_cast<std::uint16_t>(sr);
        fw = run_order_watched(*w, thug, ex, 100);
        EXPECT(fw.plain_fail);
    }
}
