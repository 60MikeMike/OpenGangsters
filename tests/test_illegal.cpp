// Illegal-economy tests: section-1 part B
// retention, PR lookup, and the exact weekly income/cost numbers the oracle
// validated against Scene1.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/economy.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/econ_state.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::data::EconState> scene1_state() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    for (const auto& s : secs)
        if (s.id == 1) return goc::data::EconState::parse_section1(s.data);
    return std::nullopt;
}

}  // namespace

// The 27x5 profit-ratio table's dims ride the stream, so a corrupt
// file must be refused — never handed to a giant assign. 0x10000 x 0x10000
// overflows an int32 product to 0 (the old guard passed it, UB, then
// allocated 2^32 ints); 0x7FFFFFFF x 0 passed too (2^31 empty rows).
GOC_TEST(illegal_profit_table_dims_guard_flow14) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(goc::data::decompress(raw), secs);
    Bytes s1;
    for (const auto& s : secs)
        if (s.id == 1) s1 = s.data;
    // The table closes the section: {i32 rows; i32 cols; rows*cols i32}.
    const std::size_t dims = s1.size() - 8 - 27 * 5 * 4;
    EXPECT(s1.size() > dims + 8);
    if (s1.size() <= dims + 8) return;
    const auto parse_with = [&](std::int32_t rows, std::int32_t cols) {
        Bytes b = s1;
        std::memcpy(b.data() + dims, &rows, 4);
        std::memcpy(b.data() + dims + 4, &cols, 4);
        try {
            return goc::data::EconState::parse_section1(b).has_value();
        } catch (...) {
            return true;   // a throw is the regression (bad_alloc)
        }
    };
    EXPECT(parse_with(27, 5));              // the stock dims still parse
    EXPECT(!parse_with(0x10000, 0x10000));  // int32 product wraps to 0
    EXPECT(!parse_with(0x7FFFFFFF, 0));     // empty rows, huge count
    EXPECT(!parse_with(-1, 5));
}

GOC_TEST(illegal_records_baked_match_spec) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto st = scene1_state();
    EXPECT(st.has_value());
    if (!st) return;
    EXPECT_EQ(st->illegal_records.size(), 15u);
    EXPECT_EQ(st->illegal_profit.size(), 27u);
    if (st->illegal_profit.size() == 27) EXPECT_EQ(st->illegal_profit[0].size(), 5u);
    // Speakeasy (type 12) spec §2.2 Scene1 column: PG 39, CCGrp 1, Time 2,
    // IC 50, IP 50, bref 1, Capacity 20, SetupCost 650, Liquor 1, Consumer 1.
    const goc::data::IllegalRecord& spk = st->illegal_records[12];
    EXPECT_EQ(spk.profit_group, 39);
    EXPECT_EQ(spk.cc_group, 1);
    EXPECT_EQ(spk.setup_weeks, 2);
    EXPECT_EQ(spk.inherent_costs, 50);
    EXPECT_EQ(spk.inherent_profit, 50);
    EXPECT_EQ(spk.bref, 1);
    EXPECT_EQ(spk.capacity, 20);
    EXPECT_EQ(spk.setup_cost, 650);
    EXPECT_EQ(spk.liquor, 1);
    EXPECT_EQ(spk.consumer, 1);
    // Stock NP: 0 everywhere except Office (type 10) = 256 with {1,1,1,1}.
    for (std::size_t t = 0; t < 15; ++t) {
        const auto& rec = st->illegal_records[t];
        if (t == 10) {
            EXPECT_EQ(rec.number_present, 256);
            for (int g = 0; g < 4; ++g) EXPECT_EQ(rec.owned_per_gang[g], 1u);
        } else {
            EXPECT_EQ(rec.number_present, 0);
        }
    }
    // Profit-table column 0 (Office CC group) is all 100s.
    for (const auto& row : st->illegal_profit) EXPECT_EQ(row[0], 100);
}

GOC_TEST(illegal_weekly_income_costs_match_oracle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto st = scene1_state();
    EXPECT(st.has_value());
    if (!st) return;
    goc::core::Economy eco(*st);

    // Oracle worked example: Speakeasy band 7 (size 100, skill 100, no front):
    // income 8690, costs 230, profit +8460 per week.
    goc::core::IllegalContext c;
    c.type = 12;
    c.land_value = 7 << 4;
    auto res = eco.evaluate_illegal(c);
    EXPECT_EQ(res.income, 8690);
    EXPECT_EQ(res.cost, 230);
    EXPECT_EQ(res.profit, 8460);

    // Speakeasy with liquor stock 500: sells 500, stock empties.
    c.liquor_stock = 500;
    res = eco.evaluate_illegal(c);
    EXPECT_EQ(res.income, 500);
    EXPECT_EQ(res.liquor_stock, 0);
    c.liquor_stock = -1;

    // Casino band 0 = -950 (negative IG in slums); band 15 = -30436: the
    // engine's real i16 overflow (35000 wraps), reproduced faithfully.
    c.type = 1;
    c.land_value = 0;
    EXPECT_EQ(eco.illegal_income(c), -950);
    c.land_value = 15 << 4;
    EXPECT_EQ(eco.illegal_income(c), -30436);

    // Moonshine Still (type 8): IG column all-zero -> income = IP.
    c.type = 8;
    c.land_value = 7 << 4;
    EXPECT_EQ(eco.illegal_income(c),
              st->illegal_records[8].inherent_profit);

    // HQ-hosted premises earn nothing (§4 guard) but still pay costs.
    c.type = 12;
    c.hq_hosted = true;
    EXPECT_EQ(eco.illegal_income(c), 0);
    EXPECT(eco.illegal_cost(c) > 0);
}
