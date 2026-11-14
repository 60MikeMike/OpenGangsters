// P3 economy tests: section-1 EconState parsing, the XTX table decoders, and the
// weekly income/cost/value formula. The strongest golden: computed profit vs the
// profit BAKED into each business cell by the original simulation (section 2).
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/economy.h"
#include "core/economy/lot_churn.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/econ_state.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {
std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
std::optional<std::string> decode_xtx_text(const fs::path& p) {
    auto raw = read_file(p);
    if (!raw) return std::nullopt;
    Bytes dec = goc::data::xtx_decode(*raw);
    return std::string(dec.begin(), dec.end());
}
fs::path data_dir() { return fs::path(GOC_GAME_ROOT) / "Data"; }

std::optional<goc::data::EconState> load_econ_state(const std::string& scene) {
    auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"));
    if (!raw) return std::nullopt;
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    if (!goc::data::parse_sections(decomp, secs)) return std::nullopt;
    for (const auto& s : secs)
        if (s.id == 1) return goc::data::EconState::parse_section1(s.data);
    return std::nullopt;
}
}  // namespace

// ---------------------------------------------------------------- XTX decoders

GOC_TEST(econ_market_share_xtx) {
    auto txt = decode_xtx_text(data_dir() / "Market Share.xtx");
    if (!txt) { std::printf("  [skip] no install\n"); return; }
    auto ms = goc::data::MarketShareTable::parse(*txt);
    EXPECT(ms.has_value());
    if (!ms) return;
    EXPECT_EQ(ms->factor(1), 100);   // 1 owned -> 100%
    EXPECT_EQ(ms->factor(2), 95);
    EXPECT_EQ(ms->factor(40), 37);
    EXPECT_EQ(ms->factor(1000), 37); // clamp beyond the table
}

GOC_TEST(econ_income_and_running_xtx_shape) {
    auto ig = decode_xtx_text(data_dir() / "Income Groups.xtx");
    auto rc = decode_xtx_text(data_dir() / "RunningCosts.xtx");
    if (!ig || !rc) { std::printf("  [skip] no install\n"); return; }
    auto income = goc::data::IntTable::parse(*ig, 41);
    auto running = goc::data::IntTable::parse(*rc, 8);
    EXPECT(income.has_value());
    EXPECT(running.has_value());
    if (income) {
        EXPECT_EQ(income->rows(), 16u);   // 16 land-value bands
        EXPECT_EQ(income->cols(), 41u);   // 41 profit groups
        EXPECT_EQ(income->at(0, 3), 500); // band 0, Tenement group
    }
    if (running) {
        EXPECT_EQ(running->rows(), 16u);
        EXPECT_EQ(running->cols(), 8u);
        EXPECT_EQ(running->at(0, 1), 40);   // band 0, Comm Size 1 (bref 1)
        EXPECT_EQ(running->at(3, 3), 500);  // band 3, Comm Size 8 (bref 3)
    }
}

// ------------------------------------------------------------- section-1 state

GOC_TEST(econ_state_parses_scene1) {
    auto st = load_econ_state("Scene1");
    if (!st) { std::printf("  [skip] no install\n"); return; }
    EXPECT_EQ(st->records.size(), 171u);
    EXPECT_EQ(st->strength_pct, 100);
    EXPECT_EQ(st->running_costs.size(), 16u);
    EXPECT_EQ(st->running_costs[0].size(), 8u);
    EXPECT_EQ(st->income_groups[0].size(), 41u);
    EXPECT_EQ(st->empty_land_cost[0].size(), 1u);
    EXPECT_EQ(st->market_share.size(), 40u);
    EXPECT_EQ(st->market_factor(1), 100);
    EXPECT_EQ(st->market_factor(2), 95);
    // Land value reductions (fire,bomb,kill,kidnap,robbery from the xtx): 16,32,32,16,16.
    EXPECT_EQ(static_cast<int>(st->land_value_reductions[0]), 16);
    EXPECT_EQ(static_cast<int>(st->land_value_reductions[1]), 32);
    // The embedded tables must equal the XTX seeds (stock scenarios ship unchanged).
    EXPECT_EQ(st->income_groups[0][3], 500);
    EXPECT_EQ(st->running_costs[3][3], 500);
    // Live state: kind 170 = Tenement block (grp 7), the city's stock, CC ~ NP ~ 20k.
    const auto& ten = st->records[170];
    EXPECT_EQ(ten.group, 7);
    EXPECT_EQ(ten.profit_group, 3);
    EXPECT(ten.city_capacity > 10000 && ten.city_capacity < 40000);
    EXPECT(ten.number_present > 10000 && ten.number_present < 40000);
    // Per-gang tenement holdings on Scene1: gangs 1..3 own one each.
    EXPECT_EQ(static_cast<int>(ten.owned_per_gang[1]), 1);
    EXPECT_EQ(static_cast<int>(ten.owned_per_gang[2]), 1);
    EXPECT_EQ(static_cast<int>(ten.owned_per_gang[3]), 1);
}

GOC_TEST(econ_state_parses_all_scenes) {
    int parsed = 0;
    for (int i = 1; i <= 10; ++i) {
        auto st = load_econ_state("Scene" + std::to_string(i));
        if (!st) continue;
        ++parsed;
        EXPECT_EQ(st->records.size(), 171u);
        EXPECT_EQ(st->market_share.size(), 40u);
    }
    if (parsed == 0) { std::printf("  [skip] no install\n"); return; }
    EXPECT_EQ(parsed, 10);
}

// ------------------------------------------------------------------- formulas

GOC_TEST(econ_income_formula_matches_hand_calc) {
    auto st = load_econ_state("Scene1");
    if (!st) { std::printf("  [skip] no install\n"); return; }
    goc::core::Economy eco(*st);

    // Kind 170 (Tenement block) at land value 58 (band 3), unowned.
    const auto& r = st->records[170];
    goc::core::BusinessContext c;
    c.kind = 170;
    c.land_value = 58;
    const long long ig = st->income_groups[3][static_cast<std::size_t>(r.profit_group)];
    long long expect_income = 100LL * 100 * ig * r.city_capacity
                              / (10000LL * r.number_present);
    expect_income += r.inherent_profit;  // economy strength 100 => no-op
    EXPECT_EQ(eco.weekly_income(c), static_cast<int>(expect_income));

    const long long rc = st->running_costs[3][static_cast<std::size_t>(r.bref)];
    const long long expect_cost = 100LL * (rc + r.inherent_costs) / 100;
    EXPECT_EQ(eco.weekly_cost(c), static_cast<int>(expect_cost));

    // Market share kicks in via the owner's live owned count (gang 1 owns 1 tenement
    // on Scene1 -> factor still 100; owning more would reduce the cost share).
    c.owner_slot = 1;
    EXPECT_EQ(eco.weekly_cost(c), static_cast<int>(expect_cost));

    auto res = eco.evaluate(c);
    EXPECT_EQ(res.profit, res.income - res.cost);
    EXPECT(res.value > 0);
    std::printf("  Tenement @LV58: income=%d cost=%d profit=%d value=%d\n",
                res.income, res.cost, res.profit, res.value);
}

GOC_TEST(econ_scene1_computed_profit_matches_baked_magnitude) {
    auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat");
    if (!raw) { std::printf("  [skip] no install\n"); return; }
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World world;
    if (!world.load(secs) || !world.grid()) return;
    EXPECT(world.economy() != nullptr);
    if (!world.economy()) return;
    const goc::core::Economy& eco = *world.economy();
    const goc::core::CityGrid& grid = *world.grid();

    // Evaluate every master business cell at its block's land value with the live
    // section-1 record state — the same inputs the original weekly tick used when
    // it baked biz_profit into section 2. Expect tight magnitude agreement.
    long total = 0, pos = 0;
    double sum_c = 0, sum_b = 0;
    for (const auto& cell : grid.cells()) {
        if (!cell.is_business() || cell.biz_kind == 0x80 || !eco.valid_kind(cell.biz_kind)) continue;
        if (cell.master_col != 0xFFFF) continue;
        goc::core::BusinessContext c;
        c.kind = cell.biz_kind;
        c.land_value = cell.land_value;
        auto res = eco.evaluate(c);
        ++total;
        if (res.income > 0) ++pos;
        sum_c += std::abs(res.profit);
        sum_b += std::abs(static_cast<double>(cell.biz_profit));
    }
    EXPECT(total > 1000);  // Scene1 has ~1500 master businesses
    if (total > 0) {
        const double pos_frac = static_cast<double>(pos) / total;
        const double mean_c = sum_c / total, mean_b = sum_b / total;
        EXPECT(pos_frac > 0.9);  // nearly all businesses gross positive income
        // Same order of magnitude as the original's baked profits (within 3x).
        EXPECT(mean_b > 0.0);
        if (mean_b > 0.0) EXPECT(mean_c / mean_b > 0.33 && mean_c / mean_b < 3.0);
        std::printf("  Scene1: %ld businesses, %.0f%% gross-positive, mean|profit| computed=%.0f baked=%.0f (ratio %.2f)\n",
                    total, pos_frac * 100.0, mean_c, mean_b, mean_b > 0 ? mean_c / mean_b : 0.0);
    }
}

namespace {
// Scripted RNG for exact drift arithmetic checks.
struct ScriptRng final : goc::core::IRng {
    std::vector<std::uint32_t> vals;
    std::size_t i = 0;
    std::uint32_t next_u32() override { return vals.empty() ? 0 : vals[i++ % vals.size()]; }
    void seed(std::uint32_t) override { i = 0; }
};
}  // namespace

GOC_TEST(econ_weekly_capacity_drift_exact) {
    goc::data::EconState st;
    goc::data::EconRecord r;
    r.group = 0;              // commercial: drifts
    r.city_capacity = 1000;
    r.cc_min = 900;
    r.cc_max = 1100;          // step = ((900+1100)/2 + 99)/100 = 10
    r.cc_trend_state = 0;
    st.records.push_back(r);
    goc::data::EconRecord hold = r;
    hold.group = 3;           // residential (non-interactive): never drifts
    st.records.push_back(hold);
    goc::data::EconRecord rnd = r;
    rnd.cc_min = rnd.cc_max = 0;  // random-capacity record: step = 0 (holds value)
    st.records.push_back(rnd);

    ScriptRng rng;
    rng.vals = {0, 0, 0};  // rand()%101 = 0 -> d = -50 -> t < 0 -> CC += step, trend--
    goc::core::weekly_capacity_drift(st, rng);
    EXPECT_EQ(st.records[0].city_capacity, 1010);
    EXPECT_EQ(static_cast<int>(st.records[0].cc_trend_state), -1);
    EXPECT_EQ(static_cast<int>(st.records[0].cc_last_delta), -50);
    EXPECT_EQ(st.records[1].city_capacity, 1000);  // group 3 untouched
    EXPECT_EQ(st.records[2].city_capacity, 1000);  // step 0: trend moves, CC holds
    EXPECT_EQ(static_cast<int>(st.records[2].cc_trend_state), -1);

    rng.vals = {100, 100, 100};  // d = +50 -> t = 50-1 = 49 > 0 -> CC -= step, trend++
    goc::core::weekly_capacity_drift(st, rng);
    EXPECT_EQ(st.records[0].city_capacity, 1000);
    EXPECT_EQ(static_cast<int>(st.records[0].cc_trend_state), 0);

    rng.vals = {50, 50, 50};  // d = 0, trend = 0 -> t = 0 -> nothing moves
    goc::core::weekly_capacity_drift(st, rng);
    EXPECT_EQ(st.records[0].city_capacity, 1000);
    EXPECT_EQ(static_cast<int>(st.records[0].cc_trend_state), 0);
    EXPECT_EQ(static_cast<int>(st.records[0].cc_last_delta), 0);
}

// REJECTED (review_2026-11): the review read the second drift test
// as the untruncated int sum, but 0x46EE80 tests BOTH branches on the
// 8-bit result — `add al, dl` then `jns` and `test al, al; jle`
// @0x46EED3-0x46EEE7 (the pseudocode's `v9` is `char`). A sum of -150 wraps
// to +106: CC -= step, trend++ — exactly the recode's int8 test.
GOC_TEST(econ_drift_both_tests_on_the_int8_econ16) {
    goc::data::EconState st;
    goc::data::EconRecord r;
    r.group = 0;
    r.city_capacity = 1000;
    r.cc_min = 900;
    r.cc_max = 1100;          // step 10
    r.cc_trend_state = -100;
    st.records.push_back(r);
    ScriptRng rng;
    rng.vals = {0};           // d = -50 -> -150 -> (i8) 106 > 0
    goc::core::weekly_capacity_drift(st, rng);
    EXPECT_EQ(st.records[0].city_capacity, 990);
    EXPECT_EQ(static_cast<int>(st.records[0].cc_trend_state), -99);
    EXPECT_EQ(static_cast<int>(st.records[0].cc_last_delta), 106);
}

// (0x627DE0 + 0x527530): the value floor is size x (6*ELC/5) with
// the per-lot truncation first. ELC 43: 6*43/5 = 51 per lot, 3 lots = 153
// (the old size*6*ELC/5 gave 154).
GOC_TEST(econ_value_floor_truncates_per_lot_econ17) {
    goc::data::EconState st;
    goc::data::EconRecord r;
    r.size = 3;
    st.records.push_back(r);
    st.empty_land_cost.assign(16, std::vector<int>{43});
    goc::core::Economy eco(st);
    goc::core::BusinessContext ctx;
    ctx.kind = 0;
    ctx.land_value = 0;
    ctx.scale = 100;
    EXPECT_EQ(eco.value(ctx, 0), 153);
}

// (0x5511A0: `if (v13 == 100) v26 = emptyIndex`): a picker loop that
// exhausts its 100 size-3 retries on a non-corner Lot picks EMPTY land — no
// build, no mask rebuild, counted as no candidate. Zone 10 always offers the
// warehouse kind (staged at size 3), so a lone non-corner Lot in a zone-10
// block exhausts: the staged churn differs from an identical unstaged one by
// exactly one no-candidate Lot and no extra build.
GOC_TEST(econ_churn_exhausted_picker_builds_nothing_econ18) {
    const auto load = []() -> std::optional<goc::core::World> {
        std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                        std::ios::binary);
        if (!f) return std::nullopt;
        goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                             std::istreambuf_iterator<char>()};
        goc::data::Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        goc::core::World w;
        if (!w.load(secs)) return std::nullopt;
        return w;
    };
    auto a = load();
    auto b = load();
    if (!a || !b || !a->econ_state()) {
        std::printf("  (skipped: no install)\n");
        return;
    }
    auto& ga = const_cast<goc::core::CityGrid&>(*a->grid());
    auto& gb = const_cast<goc::core::CityGrid&>(*b->grid());
    auto& sa = const_cast<goc::data::EconState&>(*a->econ_state());
    auto& sb = const_cast<goc::data::EconState&>(*b->econ_state());
    const auto wk = static_cast<std::size_t>(sa.group_starts[4]);
    EXPECT(wk < sa.records.size());
    if (wk >= sa.records.size()) return;
    sa.records[wk].size = 3;
    sb.records[wk].size = 3;
    // A block with no Lot and no business master at all.
    std::size_t blk = SIZE_MAX;
    for (std::size_t k = 0; k < ga.width() * ga.height() && blk == SIZE_MAX; ++k) {
        bool clean = true;
        for (int s = 0; s < 25 && clean; ++s) {
            const auto& c = ga.cell_at_slot(k, s);
            if (c.type == 1 || c.type == 3 || c.type == 9 || c.type == 2)
                clean = false;
        }
        if (clean) blk = k;
    }
    EXPECT(blk != SIZE_MAX);
    if (blk == SIZE_MAX) return;
    for (auto* g : {&ga, &gb}) g->set_block_zone(blk, 10);
    auto& lot = ga.cell_at_slot(blk, 1);   // (a=0, b=1): not a corner
    lot.type = 1;
    lot.closed_weeks = 0;
    lot.runner_gang = -1;
    goc::core::DefaultRng ra(17), rb(17);
    const auto out_a = goc::core::weekly_lot_churn(ga, sa, ra);
    const auto out_b = goc::core::weekly_lot_churn(gb, sb, rb);
    std::printf("  no-candidate %d vs %d, develops %d vs %d\n",
                out_a.no_candidate, out_b.no_candidate, out_a.develops,
                out_b.develops);
    EXPECT_EQ(out_a.no_candidate - out_b.no_candidate, 1);
    EXPECT_EQ(out_a.develops, out_b.develops);
    EXPECT_EQ(static_cast<int>(lot.type), 1);   // still a Lot: nothing built
}

// (0x627A20 @0x627B9C-0x627C21): the fencing steps run on a
// NEGATIVE word too — lim = w/30 (signed) is below the zero-extended stock,
// so lim units "convert": w = -300 with 100 counterfeit -> lim -10 -> w -400,
// stock 110; then the stolen step on -400 -> lim -66 -> w -532, stock 166.
// A positive word still converts min(stock, lim) as before.
GOC_TEST(econ_negative_word_fencing_econ13) {
    goc::data::EconState st;
    goc::data::EconRecord r;
    r.inherent_profit = -300;
    st.records.push_back(r);
    goc::core::Economy eco(st);
    goc::core::BusinessContext ctx;
    ctx.kind = 0;
    ctx.scale = 100;
    ctx.economy_strength = 100;
    ctx.cfeit_stock = 100;
    ctx.stolen_stock = 100;
    int stolen_left = -1, cfeit_left = -1;
    EXPECT_EQ(eco.weekly_income(ctx, &stolen_left, &cfeit_left), -532);
    EXPECT_EQ(cfeit_left, 110);
    EXPECT_EQ(stolen_left, 166);
    // A loss of -5 truncates both limits to 0: nothing moves.
    st.records[0].inherent_profit = -5;
    EXPECT_EQ(eco.weekly_income(ctx, &stolen_left, &cfeit_left), -5);
    EXPECT_EQ(cfeit_left, 100);
    EXPECT_EQ(stolen_left, 100);
    // Positive word: 600 -> cf min(100, 20) = 20 -> 800; stl min(100, 133)
    // = 100 -> 1000.
    st.records[0].inherent_profit = 600;
    EXPECT_EQ(eco.weekly_income(ctx, &stolen_left, &cfeit_left), 1000);
    EXPECT_EQ(cfeit_left, 80);
    EXPECT_EQ(stolen_left, 0);
}

// (0x627A20 `vt+0xC8(this) && !a3` -> income 0; 0x627C50 `vt+0xC8 ?
// 0 : IC`): a cell under works earns and fences nothing and pays RC only.
// IP 600, IC 50, RC 200: normal week income 1000 (the fencing),
// cost 250; under works income 0 with the stocks untouched, cost 200. The
// value probe (force) skips the income gate but its cost still drops IC:
// norm 600-200 = 400 -> value 2400 (vs 600-250 = 350 -> 2100).
GOC_TEST(econ_works_state_gates_income_and_ic_econ2) {
    goc::data::EconState st;
    goc::data::EconRecord r;
    r.inherent_profit = 600;
    r.inherent_costs = 50;
    st.records.push_back(r);
    st.running_costs.assign(16, std::vector<int>{200});
    goc::core::Economy eco(st);
    goc::core::BusinessContext ctx;
    ctx.kind = 0;
    ctx.scale = 100;
    ctx.economy_strength = 100;
    ctx.cfeit_stock = 100;
    ctx.stolen_stock = 100;
    const auto open = eco.evaluate(ctx);
    EXPECT_EQ(open.income, 1000);
    EXPECT_EQ(open.cost, 250);
    EXPECT_EQ(open.profit, 750);
    EXPECT_EQ(open.cfeit_left, 80);
    EXPECT_EQ(open.stolen_left, 0);
    EXPECT_EQ(eco.value(ctx, 0), 2100);
    ctx.works_active = true;
    const auto works = eco.evaluate(ctx);
    EXPECT_EQ(works.income, 0);
    EXPECT_EQ(works.cost, 200);
    EXPECT_EQ(works.profit, -200);
    EXPECT_EQ(works.cfeit_left, 100);
    EXPECT_EQ(works.stolen_left, 100);
    EXPECT_EQ(eco.weekly_income(ctx, nullptr, nullptr, /*force=*/true), 600);
    EXPECT_EQ(eco.value(ctx, 0), 2400);
}

// B7 (verify-first): the 0x54EE90 reader takes header
// bytes 1/2/3 into +0x69/+0x6E/+0x6F, so stock SP Scene10 — written with the
// district style in byte 2 — loads it into lastBusinessCount (+0x6E) on 994
// of 1280 blocks, and the 0x5511A0 LV rescale is LIVE there: after one churn
// every such block's +0x6E holds its live master count (the rescale's
// `+0x6E = cnt` write), while the byte-0 blocks never rescale.
GOC_TEST(econ_b7_scene10_lastbiz_bytes_and_live_rescale) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene10.dat",
                    std::ios::binary);
    if (!f) { std::printf("  (skipped: no install)\n"); return; }
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    EXPECT(w.load(secs));
    if (!w.econ_state()) return;
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    auto& st = const_cast<goc::data::EconState&>(*w.econ_state());
    const std::size_t nblk =
        static_cast<std::size_t>(grid.width()) * grid.height();
    std::vector<std::uint8_t> last0(nblk);
    int nonzero = 0;
    for (std::size_t b = 0; b < nblk; ++b) {
        last0[b] = grid.block_last_biz(b);
        if (last0[b] != 0) ++nonzero;
    }
    std::printf("  Scene10 blocks with +0x6E != 0: %d of %zu\n", nonzero, nblk);
    EXPECT_EQ(nonzero, 994);
    EXPECT_EQ(nblk, 1280u);
    goc::core::DefaultRng rng(5);
    goc::core::weekly_lot_churn(grid, st, rng);
    int rescaled_ok = 0, zero_ok = 0;
    for (std::size_t b = 0; b < nblk; ++b) {
        int cnt = 0;
        for (int s = 0; s < 25; ++s) {
            const auto& c = grid.cell_at_slot(b, s);
            if ((c.type == 3 || c.type == 9) && c.master_col == 0xFFFF &&
                c.master_row == 0xFFFF)
                ++cnt;
        }
        if (last0[b] != 0) {
            if (grid.block_last_biz(b) == cnt) ++rescaled_ok;
        } else if (grid.block_last_biz(b) == 0) {
            ++zero_ok;
        }
    }
    EXPECT_EQ(rescaled_ok, nonzero);
    EXPECT_EQ(zero_ok, static_cast<int>(nblk) - nonzero);
}

GOC_TEST(econ_msvc_rng_parity) {
    // The original's rand() (sub_712500) is the MSVC LCG. Known sequence for
    // srand(1): 41, 18467, 6334, 26500, 19169.
    goc::core::Msvc1998Rng rng(1);
    EXPECT_EQ(rng.next_u32(), 41u);
    EXPECT_EQ(rng.next_u32(), 18467u);
    EXPECT_EQ(rng.next_u32(), 6334u);
    EXPECT_EQ(rng.next_u32(), 26500u);
    EXPECT_EQ(rng.next_u32(), 19169u);
}

GOC_TEST(econ_weekly_tick_produces_report) {
    auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat");
    if (!raw) { std::printf("  [skip] no install\n"); return; }
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World world;
    if (!world.load(secs)) return;
    EXPECT(world.economy() != nullptr);
    world.set_ticks_per_week(10);  // fast weeks for the test
    world.scheduler().set_paused(false);
    world.scheduler().set_speed_level(0);

    EXPECT_EQ(world.last_week().businesses, 0);  // nothing before the first boundary
    const double dt_per_tick = world.scheduler().tick_seconds();
    for (int i = 0; i < 10; ++i) world.advance(dt_per_tick);
    EXPECT_EQ(world.week(), 1u);
    const auto r1 = world.last_week();           // week-1 credits (drift moves CC weekly)
    for (int i = 0; i < 10; ++i) world.advance(dt_per_tick);
    EXPECT_EQ(world.week(), 2u);
    const auto r = world.last_week();
    EXPECT_EQ(r.week, 2u);
    EXPECT(r.businesses > 1000);
    EXPECT(r.gross_income > 0);
    EXPECT(r.running_costs > 0);
    EXPECT_EQ(r.net, r.gross_income - r.running_costs);

    // Deterministic across identical runs (same seeded RNG drives the drift).
    goc::core::World w2;
    if (w2.load(secs)) {
        w2.set_ticks_per_week(10);
        w2.scheduler().set_paused(false);
        for (int i = 0; i < 20; ++i) w2.advance(dt_per_tick);
        EXPECT_EQ(w2.last_week().gross_income, r.gross_income);
        EXPECT_EQ(w2.last_week().running_costs, r.running_costs);
    }

    // Gang money — cell-level model: every gang runs
    // its HQ legal business (gross forced 0 for GangCommand runners, so the
    // gang eats -runningCost) plus its HQ Office premises (income 0, costs
    // 130..210) — the original's early-game bleed. All four weekly nets are
    // therefore NEGATIVE until rackets/collections start, and treasuries
    // reconcile exactly: cash = 30000 + sum(gang_net over both weeks).
    EXPECT_EQ(r.gang_net.size(), world.gangs().size());
    if (r.gang_net.size() == 4 && r1.gang_net.size() == 4) {
        std::size_t human = 0;
        for (std::size_t g2 = 0; g2 < world.gangs().size(); ++g2)
            if (world.gangs()[g2].human) { human = g2; break; }
        for (int g = 0; g < 4; ++g) {
            EXPECT(r.gang_net[static_cast<std::size_t>(g)] < 0);
            // AI gangs also spend outside the report (recruits, weapons,
            // bribes) — the exact reconciliation holds for the HUMAN gang
            // only; AI treasuries must simply have bled below start.
            if (static_cast<std::size_t>(g) == human) {
                EXPECT_EQ(world.gangs()[static_cast<std::size_t>(g)].cash,
                          30000 + r1.gang_net[static_cast<std::size_t>(g)] +
                              r.gang_net[static_cast<std::size_t>(g)]);
            } else {
                EXPECT(world.gangs()[static_cast<std::size_t>(g)].cash < 30000);
            }
        }
        std::printf("  gang treasuries after 2 weeks: %lld %lld %lld %lld (wk2 credits %ld/%ld)\n",
                    static_cast<long long>(world.gangs()[0].cash),
                    static_cast<long long>(world.gangs()[1].cash),
                    static_cast<long long>(world.gangs()[2].cash),
                    static_cast<long long>(world.gangs()[3].cash),
                    r.gang_net[0], r.gang_net[1]);
    }
    // The HQ RUN binding itself: 4 gang-run legal masters (one per gang).
    int run_cells[4] = {0, 0, 0, 0};
    for (const auto& cell : world.grid()->cells())
        if (cell.runner_gang >= 0 && cell.runner_gang < 4) ++run_cells[cell.runner_gang];
    for (int g = 0; g < 4; ++g) EXPECT_EQ(run_cells[g], 1);
    std::printf("  week %u report: %d businesses, income $%ld, costs $%ld, net $%ld\n",
                r.week, r.businesses, r.gross_income, r.running_costs, r.net);
}

// ---- property & order-money quote family --------------------

GOC_TEST(econ_quote_family_property_getters) {
    using goc::core::Economy;
    // Pure band formulas (0x52C8D0 / 0x55EBF0 / 0x55EC80), band 7 and edges.
    EXPECT_EQ(Economy::quote_premises(0x70, false),
              400 * (5 * 7 + 75) / 15 + 2000);                        // 4933
    EXPECT_EQ(Economy::quote_premises(0x70, true),
              (3 * (400 * (5 * 7 + 75) / 15) + 6000) >> 2);           // 3699
    EXPECT_EQ(Economy::quote_small_premises(0x70, false),
              125 * (4 * 7 + 60) / 15 + 500);                         // 1233
    EXPECT_EQ(Economy::quote_small_premises(0x70, true),
              (3 * (125 * (4 * 7 + 60) / 15) + 1500) >> 2);
    EXPECT_EQ(Economy::quote_corner_lot(0x00), 2500);
    EXPECT_EQ(Economy::quote_corner_lot(0xFF), 1250 * 15 + 2500);

    // 0x527530 empty land against Scene1's stock ELC table (40*(band+1)):
    // 6*ELC[band]/5 = 48*(band+1).
    auto st = load_econ_state("Scene1");
    if (!st) { std::printf("  [skip] no install\n"); return; }
    goc::core::Economy eco(*st);
    EXPECT_EQ(eco.quote_empty_land(0x00), 48);
    EXPECT_EQ(eco.quote_empty_land(0x75), 48 * 8);
    EXPECT_EQ(eco.quote_empty_land(0xF0), 48 * 16);
}

GOC_TEST(econ_quote_order_money_formulas) {
    auto st = load_econ_state("Scene1");
    if (!st) { std::printf("  [skip] no install\n"); return; }
    goc::core::Economy eco(*st);
    const int lv = 0x75;   // band 7
    const int band = 7;

    // E estimator (0x5294D0): legal = IP + IG[band][PG]; illegal adds the
    // strength scaling. C estimator (0x529680): IC + RC[band][bref].
    const auto& r96 = st->records[96];   // Restaurant (kind >= 15)
    EXPECT_EQ(eco.quote_income_estimate(3, 96, lv),
              r96.inherent_profit + st->income_groups[band][r96.profit_group]);
    EXPECT_EQ(eco.quote_cost_estimate(3, 96, lv),
              r96.inherent_costs + st->running_costs[band][r96.bref]);
    // Kind 3 (Art Gallery, <= 14): the IC read ALIASES illegal record 3 —
    // the original's cross-array quirk, kept where mappable.
    const auto& r3 = st->records[3];
    EXPECT_EQ(eco.quote_cost_estimate(3, 3, lv),
              st->illegal_records[3].inherent_costs +
                  st->running_costs[band][r3.bref]);
    // Illegal type 12 Speakeasy: E = IP + strength*IG/100.
    const auto& i12 = st->illegal_records[12];
    EXPECT_EQ(eco.quote_income_estimate(2, 12, lv),
              i12.inherent_profit +
                  st->strength_pct *
                      st->income_groups[band][i12.profit_group] / 100);

    // Order quotes (0x5271C0) against the estimator composition.
    const int mid3 = (r96.lv_min + r96.lv_max) >> 1;
    const int e = eco.quote_income_estimate(3, 96, lv);
    const int c = eco.quote_cost_estimate(3, 96, lv);
    const int em = eco.quote_income_estimate(3, 96, mid3);
    const int cm = eco.quote_cost_estimate(3, 96, mid3);
    EXPECT_EQ(eco.quote_order_money(3, 96, lv),
              (9 * (e + 2 * (em - cm) - c)) >> 2);
    EXPECT(eco.quote_order_money(3, 96, lv) > 0);
    // The live cell value floors the quote (vt+0xE0(15) branch).
    EXPECT_EQ(eco.quote_order_money(3, 96, lv, 1 << 20), 1 << 20);
    // Illegal types 2/8 (Press/Still) take the fixed premises form.
    EXPECT_EQ(eco.quote_order_money(2, 8, lv),
              200 * (5 * band + 75) / 15 + 2000);
    EXPECT_EQ(eco.quote_order_money(2, 2, lv), eco.quote_order_money(2, 8, lv));
    // Speakeasy setup quote: 3*(E + 4*(Em-Cm) - C)/4 on the illegal row.
    const int midi = (i12.lv_min + i12.lv_max) >> 1;
    const int ei = eco.quote_income_estimate(2, 12, lv);
    const int ci = eco.quote_cost_estimate(2, 12, lv);
    const int emi = eco.quote_income_estimate(2, 12, midi);
    const int cmi = eco.quote_cost_estimate(2, 12, midi);
    EXPECT_EQ(eco.quote_order_money(2, 12, lv),
              (3 * (ei + 4 * (emi - cmi) - ci)) >> 2);
    // Warehouse buy (6) and charity donate (7).
    EXPECT_EQ(eco.quote_order_money(6, 0, lv),
              (3 * (400 * (5 * band + 75) / 15) + 6000) >> 2);
    const int grp5 = st->group_starts[5];
    EXPECT_EQ(eco.quote_order_money(7, 1, lv),
              (band + 15) * st->records[static_cast<std::size_t>(grp5) + 1]
                                .setup_cost / 15);
    // Type 9 keys the tenement row regardless of the kind argument.
    EXPECT_EQ(eco.quote_order_money(9, 0, lv), eco.quote_order_money(9, 5, lv));
    EXPECT_EQ(eco.quote_order_money(4, 0, lv), -1);   // unquoted types
}
