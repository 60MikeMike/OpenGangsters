// XTX codec tests: the transform is involutory (decode(decode(x))==x), and it
// must decode a real Data\*.xtx into printable ASCII config text.
#include <filesystem>
#include <fstream>
#include <optional>
#include <vector>

#include "data/xtx/constants.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

namespace {
std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
}  // namespace

GOC_TEST(xtx_transform_is_involutory) {
    Bytes in;
    for (int i = 0; i < 259; ++i) in.push_back(static_cast<std::uint8_t>(i * 7 + 3));
    Bytes once = goc::data::xtx_transform(in);
    Bytes twice = goc::data::xtx_transform(once);
    EXPECT(twice == in);
    EXPECT(once != in);  // it actually changed something
}

GOC_TEST(xtx_decodes_real_table_to_ascii) {
    const fs::path data_dir = fs::path(GOC_GAME_ROOT) / "Data";
    std::error_code ec;
    if (!fs::is_directory(data_dir, ec)) { std::printf("  [skip] no install\n"); return; }
    auto raw = read_file(data_dir / "Economics.xtx");
    if (!raw) { std::printf("  [skip] no Economics.xtx\n"); return; }
    Bytes dec = goc::data::xtx_decode(*raw);
    // Decoded config should be mostly printable ASCII / whitespace.
    std::size_t printable = 0;
    for (std::uint8_t c : dec) {
        if ((c >= 0x20 && c < 0x7F) || c == '\r' || c == '\n' || c == '\t') ++printable;
    }
    EXPECT(!dec.empty());
    if (!dec.empty()) {
        const double frac = static_cast<double>(printable) / static_cast<double>(dec.size());
        EXPECT(frac > 0.95);
    }
}

// Full one-shot economy-table load (the sub_5330C0 set) with the fidelity
// fixes: all-37-column Economics rows + group stamping (D14-3), the
// Empty-Land-Cost count-line off-by-one (D14-1), and the previously-missing
// Land Value Reductions / Illegal Economics / Illegal Profit loads (D14-2).
GOC_TEST(xtx_economy_tables_full_load) {
    const fs::path data_dir = fs::path(GOC_GAME_ROOT) / "Data";
    std::error_code ec;
    if (!fs::is_directory(data_dir, ec)) { std::printf("  [skip] no install\n"); return; }
    auto t = goc::data::EconomyTables::load_from_dir(data_dir.string());
    EXPECT(t.has_value());
    if (!t) return;

    // 171 rows, group-stamped per the section-count headers:
    // 117 commercial + 33 industrial + 1 empty land + 1 residential +
    // 1 warehouse + 3 charity + 14 municipal + 1 interactive residential.
    EXPECT_EQ(t->economics.size(), 171u);
    if (t->economics.size() == 171) {
        EXPECT_EQ(t->economics[0].group, 0);
        EXPECT_EQ(t->economics[116].group, 0);
        EXPECT_EQ(t->economics[117].group, 1);
        EXPECT_EQ(t->economics[150].group, 2);   // Empty Land
        EXPECT(t->economics[150].name == "Empty Land");
        EXPECT_EQ(t->economics[151].group, 3);
        EXPECT_EQ(t->economics[152].group, 4);
        EXPECT_EQ(t->economics[153].group, 5);
        EXPECT_EQ(t->economics[156].group, 6);
        EXPECT_EQ(t->economics[170].group, 7);

        // Row 0 = Accountants: the previously-unparsed columns, stock values.
        const goc::data::EconomicsRow& acc = t->economics[0];
        EXPECT(acc.name == "Accountants");
        EXPECT_EQ(acc.setup_time, 2);
        EXPECT_EQ(acc.float_max, 5000);
        EXPECT_EQ(acc.protection, 80);
        EXPECT_EQ(acc.clothes, 5);
        EXPECT_EQ(acc.stock_value, 0);
        EXPECT_EQ(acc.capacity, 3);
        EXPECT_EQ(acc.cfeit, 1);       // Accountants launder counterfeit
        EXPECT_EQ(acc.populace, 1);
        EXPECT_EQ(acc.produce, 2);

        // Police Headquarters: guard/patrol allocation bands (8..16 / 2..6).
        for (const goc::data::EconomicsRow& r : t->economics.rows()) {
            if (r.name != "Police Headquarters") continue;
            EXPECT_EQ(r.group, 6);
            EXPECT_EQ(r.min_police_guard, 8);
            EXPECT_EQ(r.max_police_guard, 16);
            EXPECT_EQ(r.min_police_patrol, 2);
            EXPECT_EQ(r.max_police_patrol, 6);
            EXPECT_EQ(r.min_profit_out, 2);
            EXPECT_EQ(r.max_profit_out, 8);
        }
    }

    // Empty Land Cost: ELC[band] = 40*(band+1) — the count line "1" must NOT
    // be row 0 (the old off-by-one made at(0,0)==1 and at(15,0)==600).
    EXPECT_EQ(t->empty_land_cost.rows(), 16u);
    EXPECT_EQ(t->empty_land_cost.at(0, 0), 40);
    EXPECT_EQ(t->empty_land_cost.at(15, 0), 640);

    // Land Value Reductions {Fires, Bombs, Kills, Kidnaps, Robberies}.
    EXPECT_EQ(t->land_value_reductions[0], 16);
    EXPECT_EQ(t->land_value_reductions[1], 32);
    EXPECT_EQ(t->land_value_reductions[2], 32);
    EXPECT_EQ(t->land_value_reductions[3], 16);
    EXPECT_EQ(t->land_value_reductions[4], 16);

    // Illegal Economics: 15 types in file order; spot-check Speakeasy (12).
    EXPECT_EQ(t->illegal_economics.size(), 15u);
    if (t->illegal_economics.size() == 15) {
        const goc::data::IllegalEconRow& spk = t->illegal_economics[12];
        EXPECT(spk.name == "Speakeasy");
        EXPECT_EQ(spk.profit_group, 39);
        EXPECT_EQ(spk.cc_group, 1);
        EXPECT_EQ(spk.setup_weeks, 2);
        EXPECT_EQ(spk.setup_cost, 650);
        EXPECT_EQ(spk.capacity, 20);
        EXPECT_EQ(spk.liquor, 1);
        EXPECT_EQ(spk.consumer, 1);
        const goc::data::IllegalEconRow& still = t->illegal_economics[8];
        EXPECT(still.name == "Moonshine Still");
        EXPECT_EQ(still.supplier, 1);
        EXPECT_EQ(still.capacity, 12);
    }

    // Illegal Profit: 27 rows x 5 columns (row = NP/64, col = CC Grp).
    EXPECT_EQ(t->illegal_profit.rows(), 27u);
    EXPECT_EQ(t->illegal_profit.cols(), 5u);
    EXPECT_EQ(t->illegal_profit.at(0, 0), 100);
    EXPECT_EQ(t->illegal_profit.at(0, 1), 270);
    EXPECT_EQ(t->illegal_profit.at(1, 4), 120);
}

// Constants.txt service (loader 0x72AED0's 138 sequential values; file-order
// index -> global map in).
GOC_TEST(xtx_constants_load) {
    const fs::path data_dir = fs::path(GOC_GAME_ROOT) / "Data";
    std::error_code ec;
    if (!fs::is_directory(data_dir, ec)) { std::printf("  [skip] no install\n"); return; }
    auto c = goc::data::GameConstants::load_from_dir(data_dir.string());
    EXPECT(c.has_value());
    if (!c) return;
    using GC = goc::data::GameConstants;
    EXPECT_EQ(c->size(), static_cast<std::size_t>(GC::kCount));
    EXPECT_EQ(c->at(GC::kCiviliansInCity), 2000);
    EXPECT_EQ(c->at(GC::kJudges), 12);
    EXPECT_EQ(c->at(GC::kAttorneys), 12);
    EXPECT_EQ(c->at(GC::kPoliceInCity), 400);
    EXPECT_EQ(c->at(GC::kCivilianFearBase), -20);      // signed value survives
    EXPECT_EQ(c->at(GC::kCivilianHostilityRange), 130);
    EXPECT_EQ(c->at(GC::kOwnerCaseBribeBase), 500);
    EXPECT_EQ(c->at(GC::kJudgeCaseBribeMult), 20000);
    EXPECT_EQ(c->at(GC::kElectionMinBlocks), 100);
    EXPECT_EQ(c->at(GC::kElectionCostDivisor), 4);
    EXPECT_EQ(c->at(GC::kSplitLoyalty), 192);
    EXPECT_EQ(c->at(GC::kMayorPolicePatrolDivisor), 1320);
    EXPECT_EQ(c->at(GC::kRecruitSizeAddHigh), 45);
    // Out-of-range index falls back.
    EXPECT_EQ(c->at(500, 77), 77);
}
