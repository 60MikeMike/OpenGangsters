// Section-1 economy state parser.
// The scenario embeds the FULL runtime economy: per-record mutable state (current
// CityCapacity, NumberPresent, per-gang owned counts, CC-drift memory) plus copies
// of all the balance tables (RunningCosts / Income Groups / Empty Land Cost /
// Market Share / Land Value Reductions) and the illegal-economy records. This is
// the state the weekly formulas run on; Data\*.xtx only seed a NEW city.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "data/codec/dat_codec.h"

namespace goc::data {

// One legal economics record's serialized fields (74-byte stream, spec §4.2).
// File order == the runtime kind index (cell biz_kind). Names live in
// Data\Economics.xtx (same order); the scenario stream has none.
struct EconRecord {
    // -- static balance fields (mirror economics.txt) --
    int profit_group = 0;     // IncomeGroups column
    int lv_min = 0, lv_max = 0;
    int setup_time_factor = 0;
    int protection = 0;       // 0 = cannot be protected
    int content = 0, populace = 0, produce = 0;
    int type = 0;             // structural class
    int size = 0;             // lots occupied
    int inherent_costs = 0;
    int stock_value = 0;
    int inherent_profit = 0;
    int bref = 0;             // RunningCosts column
    int capacity = 0;         // stock cap unit (depot distribution targets)
    int liquor = 0;           // speakeasy-supply lane flag (+0x4E)
    int stolen = 0;           // fence lane flag (+0x4F, $2/unit)
    int cfeit = 0;            // launder lane flag (+0x50, $10/unit)
    int group = 0;            // 0 commercial .. 7 interactive residential
    // -- live state --
    std::int32_t city_capacity = 0;   // current CC (drifts weekly)
    std::int32_t cc_min = 0, cc_max = 0;
    std::int32_t number_present = 0;  // supply, in capacity units (64 per placed lot)
    std::int32_t float_max = 0;
    std::int32_t setup_cost = 0;
    std::array<std::uint16_t, 4> owned_per_gang{};  // market-share inputs
    std::int8_t cc_trend_state = 0, cc_last_delta = 0;
};

// One illegal-business record (section-1 part B, 40-byte stream body at
// city+0xA2C + 132*type).
// Type order: 0 Card Game, 1 Casino, 2 Counterfeit Press, 3 Dice Game,
// 4 Gambling Den, 5 Grifters, 6 Insider Trading, 7 Loan Shark,
// 8 Moonshine Still, 9 Numbers Racket, 10 Office, 11 Prizefight Ring,
// 12 Speakeasy, 13 Teamsters, 14 Whorehouse (15 = none).
struct IllegalRecord {
    int profit_group = 0;    // IG column (34..40)
    int cc_group = 0;        // Illegal-Profit table column 0..4
    int rc_group = 0;        // parsed, dead
    int lv_min = 0, lv_max = 0;  // placement gate (raw LV bytes)
    int setup_weeks = 0;     // "Time"
    int content = 0, populace = 0;
    int inherent_costs = 0;
    int stock_value = 0;
    int size = 0;            // protection sizing
    int inherent_profit = 0;
    int bref = 0;            // RunningCosts column (1 for all 15)
    int union_flag = 0;
    int capacity = 0;        // production stock cap unit
    std::array<std::uint16_t, 4> owned_per_gang{};
    std::array<std::uint16_t, 4> owner_spill{};
    int setup_cost = 0;
    std::int32_t number_present = 0;  // units of 1/64 business
    int liquor = 0, stolen = 0, counterfeit = 0, supplier = 0, consumer = 0;
};

struct EconState {
    std::vector<EconRecord> records;      // index == kind
    int strength_pct = 100;               // 80/100/120 applied copy (mgr+0x6C)
    // Record-group partition: counts + first indexes,
    // groups 0 commercial, 1 industrial, 2 empty land, 3 -, 4 warehouse,
    // 5 charity, 6 municipal, 7 interactive residential.
    std::array<std::int32_t, 8> group_counts{};
    std::array<std::int32_t, 8> group_starts{};
    // Empty-Land record index (= grp0count + grp1count; picker "no candidate").
    int empty_land_index() const {
        return static_cast<int>(group_counts[0] + group_counts[1]);
    }
    // Tables, band-major: [land-value band 0..15][column]. Signed (IG has negatives).
    std::vector<std::vector<int>> running_costs;    // 16 x rcCols (8)
    std::vector<std::vector<int>> income_groups;    // 16 x igCols (41)
    std::vector<std::vector<int>> empty_land_cost;  // 16 x 1
    std::vector<int> market_share;                  // factor % by owned-1
    std::array<std::uint8_t, 5> land_value_reductions{};  // fire,bomb,kill,kidnap,robbery
    // Illegal economy (section-1 part B): 15 records + the 27x5 profit-ratio
    // table (stored column-major in the stream; kept row-major here).
    std::vector<IllegalRecord> illegal_records;     // index == illegal type
    std::vector<std::vector<int>> illegal_profit;   // [row NP/64][col CCGroup]

    // PR lookup (sub_4FB880): row = NP>>6 clamped, column = record.cc_group.
    int illegal_pr(int type, std::int32_t np_override = -1) const {
        if (type < 0 || static_cast<std::size_t>(type) >= illegal_records.size() ||
            illegal_profit.empty())
            return 100;
        const IllegalRecord& rec = illegal_records[static_cast<std::size_t>(type)];
        std::int32_t np = np_override >= 0 ? np_override : rec.number_present;
        std::size_t row = static_cast<std::size_t>(np >> 6);
        if (row >= illegal_profit.size()) row = illegal_profit.size() - 1;
        const auto& r = illegal_profit[row];
        if (rec.cc_group < 0 || static_cast<std::size_t>(rec.cc_group) >= r.size()) return 100;
        return r[static_cast<std::size_t>(rec.cc_group)];
    }

    int market_factor(int owned) const {
        if (market_share.empty()) return 100;
        if (owned < 1) owned = 1;
        std::size_t i = static_cast<std::size_t>(owned - 1);
        if (i >= market_share.size()) i = market_share.size() - 1;
        return market_share[i];
    }

    // Parse a section-1 payload (scenario dialect by default; save dialect adds
    // the D9 name/grammar strings). Enforces the spec's cursor invariant:
    // consuming the whole stream must land exactly on the payload end. Returns
    // nullopt on any bound violation or cursor mismatch.
    static std::optional<EconState> parse_section1(const Bytes& payload,
                                                   bool save_dialect = false);
};

}  // namespace goc::data
