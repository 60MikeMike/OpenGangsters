// Weekly economy model — faithful reimplementation of the RE'd formulas
// ("THE WEEKLY ECONOMY MODEL"): legal business income, running
// costs, and value. Runs on the scenario's live economy state (data::EconState,
// section 1): per-record current CityCapacity / NumberPresent / per-gang owned
// counts plus the embedded balance tables. Pure functions of (state, inputs) —
// unit-testable in isolation.
#pragma once

#include <cstdint>

#include "core/rng/rng.h"
#include "data/scenario/econ_state.h"

namespace goc::core {

// Per-business inputs for one weekly evaluation (the rest comes from the state).
struct BusinessContext {
    int kind = 0;          // economics file-order index (cell biz_kind)
    int land_value = 58;   // block land value (band = land_value >> 4)
    int owner_slot = -1;   // gang slot 0..3, or -1 = ungoverned (market factor 100%)
    int scale = 100;       // per-cell scale byte 80..120 (cell +0x4C, default 100)
    int manager_pct = 100; // 100, or 80 + 20*(skillA+skillB)/126 with a runner
    int economy_strength = 100;  // 80/100/120 from the scenario "Economy" setting
    // Contraband stocks to fence this week (lines 60-85):
    // counterfeit laundered up to income/30 units @ $10, stolen fenced up to
    // income/6 units @ $2. Pass the cell's stock words; results in the outputs.
    int stolen_stock = 0;
    int cfeit_stock = 0;
    // The cell's works state (+0x38 & 7: fire damage 1-3, repair,
    // new construction 4) is non-zero. 0x627A20's first gate
    // (vt+0xC8 -> 0x5268B0 `this[14] & 7`) zeroes the week's income before
    // any fencing unless `force` (the 0x627DE0 value probe), and 0x627C50
    // drops the inherent cost (record +66) from the bill: the business
    // trades at -RC while the works run.
    bool works_active = false;
    // The same early-out's flag-window arm: vt+0x88 = 0x5275A0 `(+0x38 >> 3)
    // & 0x7FF`, tested `& 0xE0`. The booked Shut Down (0x686610: window
    // `& 0xFEFF | 0xC0`) and Sell (0x686740: `& 0xFCBF | 0x240`) both set
    // window bit 6, so a booked
    // business earns nothing and fences nothing in its final money tick
    // (unless force); the bill keeps IC (0x627C50 never reads the window).
    bool window_gated = false;
};

struct BusinessResult {
    int income = 0;   // $ gross this week
    int cost = 0;     // $ running cost this week
    int profit = 0;   // income - cost
    int value = 0;    // sale/asset value
    int stolen_left = 0;  // stock remaining after fencing
    int cfeit_left = 0;
};

// Inputs for one illegal-premises weekly evaluation
// (§5).
struct IllegalContext {
    int type = 15;         // illegal type 0..14 (15 = none)
    int land_value = 58;   // hosting cell/block LV byte (band = LV >> 4)
    int size = 100;        // premises +0x5C efficiency 80..120
    int skill = 100;       // front staff: 50*(b5+af)/126+80; 100 without a front
    int takings = 0;       // front's takings word (added except Press/Still/Office)
    int front_owner = -1;  // front owner gang slot (cost market-share quirk input)
    bool hq_hosted = false;      // kind-30 host: income forced 0
    bool being_setup = false;    // status != 0: income 0, IC dropped from costs
    std::int32_t np_override = -1;  // NumberPresent override for the PR row
    int liquor_stock = -1;       // Speakeasy: cap income by stock (-1 = no cap)
};

struct IllegalResult {
    int income = 0;        // i16 semantics preserved (overflow bug faithful)
    int cost = 0;
    int profit = 0;
    int liquor_stock = 0;  // remaining stock after Speakeasy sales
};

// Weekly market-demand drift (EconTable_WeeklyCapacityDrift sub_46EE80) — exact
// arithmetic. Mutates CityCapacity + trend memory of every record in the drifting
// groups (0 commercial, 1 industrial, 4 warehouse, 7 interactive residential):
//   step = ((CCMin+CCMax)/2 + 99)/100;  d = rand()%101 - 50;  t = (int8)(d + trendState);
//   lastDelta = t;  if (t<0) { CC += step; trendState--; } else if (t>0) { CC -= step; trendState++; }
// (Momentum walk; no clamping. step==0 for random-capacity records, so they hold.)
void weekly_capacity_drift(data::EconState& state, IRng& rng);

class Economy {
public:
    // Non-owning; the state must outlive the Economy.
    explicit Economy(const data::EconState& state) : st_(state) {}

    static int band_of(int land_value) {
        int b = land_value >> 4;
        return b < 0 ? 0 : (b > 15 ? 15 : b);
    }

    // Legal income (sub_627A20): scale*pct*IncomeGroups[band][pg]*CC/(10000*NP)
    //   + InherentProfit + contraband fencing, all * economyStrength/100
    //   (§5.2 order: IP and fencing land BEFORE the strength scaling), every
    //   stage truncated through a signed WORD like the original (05 §3.1/D1).
    //   `force` = the value probe's mode (skips the contraband conversion).
    int weekly_income(const BusinessContext& c, int* stolen_left = nullptr,
                      int* cfeit_left = nullptr, bool force = false) const;
    // Running cost (sub_627C50): MarketShare[owned-1]% * (RunningCosts[band][bref] + IC) / 100.
    int weekly_cost(const BusinessContext& c) const;
    // Value (sub_627DE0): max(3*(lastProfit + 2*normProfit), lots*6*ELC[band]/5)
    // with normProfit = forced income-cost at the record's (LVMin+LVMax)>>1
    // and lots = 8 for kind 9, record Size otherwise.
    int value(const BusinessContext& c, int last_profit) const;

    BusinessResult evaluate(const BusinessContext& c) const;

    // ---- property & order-money quote family ---------------
    // Standalone value getters for buy/setup pricing (UI panels + the AI's
    // order-money authoring). `land_value` = the hosting block's LV byte.
    // 0x527530 empty-land quote: 6*ELC[band]/5 (stock table: 48*(band+1)).
    int quote_empty_land(int land_value) const;
    // 0x52C8D0 premises quote (`special` = the vt+0xDC variant gate).
    static int quote_premises(int land_value, bool special);
    // 0x55EBF0 small-premises quote.
    static int quote_small_premises(int land_value, bool special);
    // 0x55EC80 corner-lot quote: 1250*band + 2500.
    static int quote_corner_lot(int land_value);
    // 0x5271C0 Property_QuoteOrderPrice(type, kind) — the order-money
    // authoring quotes. type 2 = illegal premises setup (kind = illegal
    // type; Press/Still take a fixed form), 3 = legal business setup
    // (kind = economics row), 6 = warehouse buy, 7 = charity donate
    // (kind = charity sub-kind, grp5-relative), 9 = residential build
    // (tenement row). `cell_value` = the target cell's live value — the
    // vt+0xE0(15) floor applied on types 2/3/9 (pass <= 0 without a cell).
    // Other types return -1 like the original.
    int quote_order_money(int type, int kind, int land_value,
                          int cell_value = 0) const;
    // The 0x5294D0 / 0x529680 income & running-cost estimators behind the
    // order quotes (exposed for tests): E = IP + IG[band][PG] (type 2
    // strength-scaled: IP + strength*IG/100), C = IC + RC[band][bref]
    // (types 3/9 read IC through the original's cross-array quirk — see
    // the .cpp note). Types 6/7 estimate 0.
    int quote_income_estimate(int type, int kind, int land_value) const;
    int quote_cost_estimate(int type, int kind, int land_value) const;

    // (16b): the owned-charity weekly cost — the pure
    // running-cost sink an owned soup kitchen books "through the model"
    // (charity weekly 0x55F270; all income columns authored 0). The C
    // shape without a market-share factor: RC[band][bref] + IC of the
    // charity record (grp5 sub-kind).
    int charity_weekly_cost(int subkind, int land_value) const {
        const int k = static_cast<int>(st_.group_starts[5]) + subkind;
        if (!valid_kind(k)) return 0;
        const data::EconRecord& rec = record(k);
        return table_at(st_.running_costs, band_of(land_value), rec.bref) +
               rec.inherent_costs;
    }

    // Illegal weekly income (sub_6ED5C0) — exact i16 truncation chain:
    //   w = i16(size*skill*PR*IG/1e6); w = i16(w*strength/100); w = i16(w+IP);
    //   [+takings unless Press/Still/Office]; Speakeasy capped by liquor stock.
    // HQ-hosted or in-setup premises earn 0.
    int illegal_income(const IllegalContext& c, int* liquor_left = nullptr) const;
    // Illegal running costs (sub_6ED7A0): MS% * (RC[band][bref] + IC) / 100,
    // where MS indexes the LEGAL record array by the ILLEGAL type id (original
    // engine quirk) and IC drops while status != 0.
    int illegal_cost(const IllegalContext& c) const;
    IllegalResult evaluate_illegal(const IllegalContext& c) const;

    bool valid_illegal(int type) const {
        return type >= 0 && static_cast<std::size_t>(type) < st_.illegal_records.size();
    }

    bool valid_kind(int kind) const {
        return kind >= 0 && static_cast<std::size_t>(kind) < st_.records.size();
    }
    // EconTable_DemandRatio 0x46F1F0 (T:0x4071E4)
    // — `NP ? 100·CC / NP : 0` over the live record (CC +0x58, NP +0x64).
    // Its sole caller is BizPanel::populate 0x6B10A0 (L131-139), which
    // stores it at panel+0x158 for lot types 3/5/9 and lets the panel body
    // 0x6B1840 print the banded "Market:" row after "Status:"
    // (market_band). Illegal premises (type 2, kind != 10) feed the same
    // row from 0x4FB880 instead (unported here).
    int demand_ratio(int kind) const {
        if (!valid_kind(kind)) return 0;
        const data::EconRecord& r = record(kind);
        return r.number_present != 0 ? 100 * r.city_capacity / r.number_present
                                     : 0;
    }
    // The 0x6B1840 "Market:" bands (strings 0x7BBFC8..0x7BC01C): 0 Slumped
    // (< 70), 1 Poor (70..90), 2 Stable (91..109), 3 Good (110..129), 4
    // Booming (> 129).
    static int market_band(int ratio) {
        return ratio < 70 ? 0 : ratio <= 90 ? 1 : ratio <= 109 ? 2
                                                : ratio <= 129 ? 3 : 4;
    }
    static const char* market_band_name(int band) {
        static const char* const kNames[5] = {"Slumped", "Poor", "Stable",
                                              "Good", "Booming"};
        return band >= 0 && band < 5 ? kNames[band] : "";
    }
    const data::EconRecord& record(int kind) const {
        return st_.records[static_cast<std::size_t>(kind)];
    }
    const data::EconState& state() const { return st_; }

private:
    const data::EconState& st_;

    int table_at(const std::vector<std::vector<int>>& t, int band, int col) const {
        if (band < 0 || band >= static_cast<int>(t.size())) return 0;
        const auto& row = t[static_cast<std::size_t>(band)];
        if (col < 0 || col >= static_cast<int>(row.size())) return 0;
        return row[static_cast<std::size_t>(col)];
    }
};

}  // namespace goc::core
