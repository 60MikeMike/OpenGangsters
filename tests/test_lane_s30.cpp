// (2026-11-15): the open sim rows.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/economy/economy.h"
#include "core/economy/gang_finance.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool s30_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> s30_scene1() {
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

std::size_t s30_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

}  // namespace

// The human's demotion keeps the man's wage and demand. 0x67D3D0
// L80-L84 builds the new 0xCC hood with 0x6F8C60, whose base copy 0x4614C0 (L30-L40) takes
// +0x7E and +0x9A from the lieutenant; only +0xBC / +0xC0 are cleared afterwards.
GOC_TEST(s30_sim19_demotion_keeps_wage_and_demand) {
    if (!s30_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s30_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = s30_human(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(human) && all[i].raw_tag == 29)
            hood = i;
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    EXPECT(w->promote_member(hood, 0));
    all[hood].wage = 173;
    all[hood].wage_demand = 191;
    EXPECT_EQ(w->demote_lieutenant(hood), 173);
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 29);
    EXPECT_EQ(static_cast<int>(all[hood].wage), 173);
    EXPECT_EQ(static_cast<int>(all[hood].wage_demand), 191);
}

// S30 item 2 (U9.4 leftover): a Donate with no amount pays 0x4038DC = 0x55EC80 (1250 *
// (LV >> 4) + 2500 on the target cell's block land value), which both retail producers
// stamp (0x5B8920 L83-L100, 0x4B35F0 L48); the recode's fallback was a flat $500.
GOC_TEST(s30_donate_without_an_amount_pays_the_corner_lot_quote) {
    if (!s30_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s30_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = w->entities_mutable().all_mutable();
    std::size_t thug = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && thug == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].gang >= 0 && all[i].gang <= 3)
            thug = i;
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const auto g = static_cast<std::size_t>(all[thug].gang);
    const goc::core::Cell* dest = nullptr;
    for (const auto& c : w->grid()->cells())
        if (c.is_business() && c.land_value >= 0x40 && w->movement().walkable(c.fine_col, c.fine_row - 1)) {
            dest = &c;
            break;
        }
    EXPECT(dest != nullptr);
    if (!dest) return;
    all[thug].fine_col = dest->fine_col;
    all[thug].fine_row = static_cast<std::uint16_t>(dest->fine_row - 1);
    w->debug_set_gang_cash(g, 50000);
    const std::int64_t prot0 = w->gangs()[g].ledger.protection_paid;
    const int lv0 = dest->land_value;   // the settle's goodwill adds 16 afterwards
    goc::core::Order d;
    d.kind = goc::core::OrderKind::DeliverMoney;
    d.dest_col = dest->fine_col;
    d.dest_row = dest->fine_row;
    d.money = 0;
    w->orders().clear(thug);
    w->orders().assign(thug, d);
    for (int t = 0; t < 3000 && w->orders().queue(thug)->has_current(); ++t)
        w->debug_run_ticks(1);
    const long long paid = w->gangs()[g].ledger.protection_paid - prot0;
    const int quote = goc::core::Economy::quote_corner_lot(lv0);
    std::printf("  LV %d: paid %lld, quote %d\n", lv0, paid, quote);
    EXPECT_EQ(paid, static_cast<long long>(quote));
}

// S30 item 2 (U9 leftover): a legal build pools its money on the building (0x4CD2E0 case 3
// -> 0x628D60: `+0x60 := order +28`) and the funded works stanza (0x6272B0 L115-L132) pays
// pool / weeks left into +0x508; nothing is charged at the settle.
GOC_TEST(s30_legal_build_pools_its_money_and_pays_by_installments) {
    if (!s30_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s30_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    goc::core::Cell* lot = nullptr;
    for (auto& c : grid->cells_mutable())
        if (c.type == 1 && c.runner_gang < 0) { lot = &c; break; }
    EXPECT(lot != nullptr);
    if (!lot) return;
    auto& all = w->entities_mutable().all_mutable();
    std::size_t thug = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && thug == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].gang >= 0 && all[i].gang <= 3)
            thug = i;
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const auto g = static_cast<std::size_t>(all[thug].gang);
    bool parked = false;
    for (int r = 1; r <= 5 && !parked; ++r)
        for (int dy = -r; dy <= r && !parked; ++dy)
            for (int dx = -r; dx <= r && !parked; ++dx)
                if (w->movement().walkable(lot->fine_col + dx, lot->fine_row + dy)) {
                    all[thug].fine_col = static_cast<std::uint16_t>(lot->fine_col + dx);
                    all[thug].fine_row = static_cast<std::uint16_t>(lot->fine_row + dy);
                    parked = true;
                }
    EXPECT(parked);
    w->debug_set_gang_cash(g, 50000);
    const std::int64_t setup0 = w->gangs()[g].ledger.setup_paid;
    goc::core::Order b3;
    b3.kind = goc::core::OrderKind::SetUpBusiness;
    b3.dest_col = lot->fine_col;
    b3.dest_row = lot->fine_row;
    b3.setup_mode = 3;
    b3.bkind = 16;   // Cafe (size 1; S37: a size-3 row builds only its line, 0x556110 case 3)
    b3.money = 3000;
    w->orders().clear(thug);
    w->orders().assign(thug, b3);
    for (int t = 0; t < 3000 && w->orders().queue(thug)->has_current(); ++t)
        w->debug_run_ticks(1);
    std::printf("  type %d, setup lane +%lld, pool %u over %u weeks\n",
                static_cast<int>(lot->type),
                static_cast<long long>(w->gangs()[g].ledger.setup_paid - setup0),
                lot->works_pool, static_cast<unsigned>(lot->works_weeks));
    EXPECT_EQ(static_cast<int>(lot->type), 3);
    const unsigned weeks = lot->works_weeks;
    // S43: 0x4CD2E0's first tick (@0x4CD649 0x6272B0): pool / count paid at the settle.
    const long long settle_paid = 3000 / static_cast<long long>(weeks + 1);
    EXPECT_EQ(w->gangs()[g].ledger.setup_paid - setup0, settle_paid);
    EXPECT_EQ(lot->works_pool, static_cast<std::uint32_t>(3000 - settle_paid));   // S43 (@0x4CD649)
    EXPECT(lot->works_funded);
    EXPECT_EQ(static_cast<int>(lot->works_state), 4);
    EXPECT(weeks > 0);
    if (weeks == 0) return;
    std::vector<goc::core::GangDef> gs = w->gangs();
    const long long cash1 = gs[g].cash;
    goc::core::weekly_works_pass(*grid, gs, nullptr);
    const long long inst = (3000 - settle_paid) / weeks;   // S43: 0x4CD2E0's first tick (@0x4CD649)
    EXPECT_EQ(static_cast<long long>(gs[g].cash), cash1 - inst);
    // S43: 0x4CD2E0's first tick (@0x4CD649 0x6272B0) booked settle_paid before this pass.
    EXPECT_EQ(static_cast<long long>(gs[g].ledger.setup_paid - setup0), settle_paid + inst);
    EXPECT_EQ(lot->works_pool, static_cast<std::uint32_t>(3000 - settle_paid - inst));   // S43
    // The rest of the works: each pass pays pool / weeks left until the weeks run out, so
    // the whole money reaches +0x508 and the pool is spent (6272B0 L115-L132, then L134-L141).
    int passes = 1;
    while (lot->works_weeks > 0 && passes < 64) {
        goc::core::weekly_works_pass(*grid, gs, nullptr);
        ++passes;
    }
    std::printf("  %d passes: setup lane +%lld, cash -%lld, pool %u\n", passes,
                static_cast<long long>(gs[g].ledger.setup_paid - setup0),
                static_cast<long long>(cash1 - gs[g].cash), lot->works_pool);
    EXPECT_EQ(passes, static_cast<int>(weeks));
    EXPECT_EQ(static_cast<long long>(gs[g].ledger.setup_paid - setup0), 3000LL);
    // S43: 0x4CD2E0's first tick (@0x4CD649 0x6272B0) paid settle_paid before cash1.
    EXPECT_EQ(static_cast<long long>(cash1 - gs[g].cash), 3000LL - settle_paid);
    EXPECT_EQ(lot->works_pool, 0u);
    EXPECT_EQ(static_cast<int>(lot->works_state), 0);
}

// (re-checked against the landed code): the human's targeted poach
// no longer re-factions at once. 0x4CF0A0's person arm (L209-L260) lists the man on the
// recruiter's +0x27C and the accepted offer sets +0x84 |= 0x100000 (L348-L350): he stays
// his old gang's until its next reset releases him (World::run_weekly_crew_morale).
GOC_TEST(s30_sim21_human_targeted_poach_lists_and_marks_the_leaver) {
    if (!s30_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s30_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const int h = static_cast<int>(s30_human(*w));
    auto& all = w->entities_mutable().all_mutable();
    std::size_t rec = SIZE_MAX, tgt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.arrested || e.custody) continue;
        if (rec == SIZE_MAX && e.gang == h && e.raw_tag == 29) rec = i;
        if (tgt == SIZE_MAX && e.gang >= 0 && e.gang <= 3 && e.gang != h && e.raw_tag == 29) tgt = i;
    }
    EXPECT(rec != SIZE_MAX && tgt != SIZE_MAX);
    if (rec == SIZE_MAX || tgt == SIZE_MAX) return;
    const int old_gang = all[tgt].gang;
    bool parked = w->movement().walkable(all[rec].fine_col, all[rec].fine_row);
    for (int r = 1; r <= 8 && !parked; ++r)
        for (int dy = -r; dy <= r && !parked; ++dy)
            for (int dx = -r; dx <= r && !parked; ++dx)
                if (w->movement().walkable(all[rec].fine_col + dx, all[rec].fine_row + dy)) {
                    all[rec].fine_col = static_cast<std::uint16_t>(all[rec].fine_col + dx);
                    all[rec].fine_row = static_cast<std::uint16_t>(all[rec].fine_row + dy);
                    parked = true;
                }
    EXPECT(parked);
    // Stand the man beside the recruiter, loyal to nobody, on a cell that fears nobody.
    all[tgt].fine_col = all[rec].fine_col;
    all[tgt].fine_row = all[rec].fine_row;
    all[tgt].loyalty = 0;
    all[rec].intelligence = 200;
    if (auto* c = const_cast<goc::core::Cell*>(w->grid()->at(all[tgt].fine_col, all[tgt].fine_row)))
        c->occ_fear[static_cast<std::size_t>(h)] = 0;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Recruit;
    o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    for (int t = 0; t < 600 && w->orders().queue(rec)->has_current(); ++t) w->debug_run_ticks(1);
    const auto& list = w->recruit_list(static_cast<std::size_t>(h));
    const bool listed =
        std::find(list.begin(), list.end(), static_cast<std::uint32_t>(tgt) + 1) != list.end();
    std::printf("  target gang %d (was %d), leaving %d, listed %d\n", all[tgt].gang, old_gang,
                all[tgt].leaving ? 1 : 0, listed ? 1 : 0);
    EXPECT_EQ(all[tgt].gang, old_gang);
    EXPECT(all[tgt].leaving);
    EXPECT(listed);
}

// (0x4BEEE0): the hire register 0x6D8D10 L20-L21 calls 0x4BEEE0 on a class-26 man,
// `memset(+176, 0, 0x40); +240 = 0`: the accountant's evasion ring +0xB0 i32[16] and its
// slot byte +0xF0 (Entity::evasion_ring / evasion_slot) start empty in his new gang.
GOC_TEST(s30_sim24_hiring_an_accountant_clears_his_evasion_ring) {
    if (!s30_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s30_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t h = s30_human(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::size_t acct = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && acct == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 26 &&
            all[i].gang != static_cast<int>(h))
            acct = i;
    EXPECT(acct != SIZE_MAX);
    if (acct == SIZE_MAX) return;
    for (std::size_t k = 0; k < all[acct].evasion_ring.size(); ++k)
        all[acct].evasion_ring[k] = static_cast<std::int32_t>(100 + k);
    all[acct].evasion_slot = 7;
    w->debug_list_recruit(h, static_cast<std::uint32_t>(acct) + 1);
    EXPECT(w->hire_listed(acct, World::ListedHire::Pool));
    EXPECT_EQ(all[acct].gang, static_cast<int>(h));
    int nonzero = 0;
    for (const std::int32_t v : all[acct].evasion_ring) nonzero += v != 0;
    std::printf("  ring words left %d, slot %u\n", nonzero,
                static_cast<unsigned>(all[acct].evasion_slot));
    EXPECT_EQ(nonzero, 0);
    EXPECT_EQ(static_cast<int>(all[acct].evasion_slot), 0);
}
