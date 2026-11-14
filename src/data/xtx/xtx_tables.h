// Typed parsers for the decoded XTX game-balance tables (TSV text produced by the
// XTX codec). Column layout is read from each table's header row (the line
// containing "bref"/"Gp"), so the parser is robust to column count. Carries the
// FULL Economics schema (all 37 columns + the 5 grammar strings + the loader-
// stamped group id)
// plus the companion tables of the original one-shot loader sub_5330C0.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace goc::data {

struct EconomicsRow {
    std::string name;
    int profit_group = 0;   // "Gp"  -> IncomeGroups column (record +0x34)
    int city_capacity = 0;  // "CC"  base demand (+0x58)
    int cc_min = 0;         // "CC Min" (+0x5C)
    int cc_max = 0;         // "CC Max" (+0x60)
    int number_present = 0; // "NP"  initial count target (+0x64)
    int rc_group = 0;       // "RC"  (+0x35; DEAD in the engine — bref drives costs)
    int lv_min = 0;         // "LV Min" land-value band gate (+0x36)
    int lv_max = 0;         // "LV Max" (+0x37)
    int setup_time = 0;     // "Time" build weeks for order-built businesses (+0x38)
    int float_max = 0;      // "Ft Max" till float cap (+0x68)
    int protection = 0;     // "PR" racket demand base $ (+0x3A; 0 = unprotectable)
    int content = 0;        // "CT" crate content 0none/1cars/2goods/3trucks/4guns (+0x3C)
    int populace = 0;       // "Pop" (+0x3D; no engine reader)
    int produce = 0;        // "Prod" (+0x3E; no engine reader)
    int type = 0;           // "Type" structural class 0..12 (+0x3F)
    int size = 0;           // "Size" footprint lots (+0x40)
    int clothes = 0;        // "Clothes" occupier/staff sprite dress (+0x41)
    int inherent_costs = 0; // "IC" (+0x42)
    int stock_value = 0;    // "SV" (+0x43; no engine reader)
    int inherent_profit = 0;  // "IP" (+0x44)
    int bref = 0;           // "bref" -> RunningCosts column (+0x45; THE cost driver)
    int setup_cost = 0;     // "Set up" (+0x6C)
    int union_flag = 0;     // "Union" (+0x46; no engine reader)
    int min_police_guard = 0;   // "mn Pl G" (+0x47)
    int max_police_guard = 0;   // "mx Pl G" (+0x48)
    int min_police_patrol = 0;  // "mn Pl P" (+0x49)
    int max_police_patrol = 0;  // "mx Pl P" (+0x4A)
    int fbi_guard = 0;      // "FBI Grd" (+0x4B)
    int capacity = 0;       // "Capacit" stock cap unit (+0x4C)
    int liquor = 0;         // "Liquor" speakeasy-supply lane flag (+0x4E)
    int stolen = 0;         // "Stolen" fence lane flag (+0x4F)
    int cfeit = 0;          // "C.feit" launder lane flag (+0x50)
    int supplier = 0;       // "S.plier" (+0x51; no engine reader)
    int consumer = 0;       // "Consumer" (+0x52; no engine reader)
    int min_profit_out = 0; // "Mn POut" police-allocation weight (+0x80)
    int max_profit_out = 0; // "Mx POut" (+0x81; no engine reader)
    // Loader-stamped group id (+0x4D): 0 commercial, 1 industrial, 2 empty land,
    // 3 residential, 4 warehouse, 5 charity, 6 municipal, 7 interactive
    // residential. Stamped from the group-section count rows, not a file column.
    int group = 0;
    // The 5 grammar strings ("An X"/"the X"/"at the X"/"of the X"/"on the X").
    std::array<std::string, 5> grammar{};
};

class EconomicsTable {
public:
    // Parse decoded Economics.xtx text (already XTX-decoded to TSV).
    static std::optional<EconomicsTable> parse(const std::string& text);
    static std::optional<EconomicsTable> load(const std::string& path);

    std::size_t size() const { return rows_.size(); }
    const EconomicsRow& operator[](std::size_t i) const { return rows_[i]; }
    const std::vector<EconomicsRow>& rows() const { return rows_; }
    // Rows are stored in file order; index == the cell+0x44 "kind" byte.

private:
    std::vector<EconomicsRow> rows_;
};

// A rectangular integer table decoded from an XTX file (rows of tab-separated ints
// after a header count line). Used for Income Groups (16x41), RunningCosts (16x8),
// Empty Land Cost (16x1), Illegal Profit (27x5). Comment (#) / blank lines skip.
class IntTable {
public:
    // Parse `expected_cols` ints per data row (0 = infer from the first data row).
    static std::optional<IntTable> parse(const std::string& text, int expected_cols = 0);
    static std::optional<IntTable> load(const std::string& path, int expected_cols = 0);

    std::size_t rows() const { return rows_.size(); }
    std::size_t cols() const { return rows_.empty() ? 0 : rows_[0].size(); }
    int at(std::size_t r, std::size_t c) const {
        if (r >= rows_.size() || c >= rows_[r].size()) return 0;
        return rows_[r][c];
    }

private:
    std::vector<std::vector<int>> rows_;
};

// Market Share: rows of {ownedCount, factorPercent}; factor(owned) indexes by owned-1.
class MarketShareTable {
public:
    static std::optional<MarketShareTable> parse(const std::string& text);
    static std::optional<MarketShareTable> load(const std::string& path);
    // factor % for `owned` businesses of a kind by one owner (owned>=1). Clamped.
    int factor(int owned) const;
    std::size_t size() const { return factor_.size(); }

private:
    std::vector<int> factor_;  // index 0 => owned 1
};

// One Illegal Economics.xtx row (15 illegal types, file order == illegal type
// id). Token-order parse — the original reader 0x4FB0E0 reads sequential
// tokens, and the stock file's name column uses a VARIABLE tab count, so
// header-position mapping would shift columns (unlike the legal table).
struct IllegalEconRow {
    std::string name;
    int profit_group = 0;   // "PG" IncomeGroups column 34..40
    int cc_group = 0;       // "CC Grp" Illegal-Profit table column 0..4
    int rc_group = 0;       // "RCG" (dead)
    int lv_min = 0;         // "Lvmin" placement gate
    int lv_max = 0;         // "Lvmax"
    int setup_weeks = 0;    // "Time"
    int content = 0;        // "Content"
    int populace = 0;       // "Popul."
    int inherent_costs = 0; // "IC"
    int stock_value = 0;    // "SV"
    int size = 0;           // "Size" (protection sizing)
    int inherent_profit = 0;  // "IP"
    int bref = 0;           // "bref" RunningCosts column
    int setup_cost = 0;     // "Set up"
    int union_flag = 0;     // "Union"
    int capacity = 0;       // "Capacit" production stock cap unit
    int liquor = 0;         // "Liquor"
    int stolen = 0;         // "Stolen"
    int cfeit = 0;          // "C.feit"
    int supplier = 0;       // "S.plier"
    int consumer = 0;       // "Consumer"
    std::array<std::string, 5> grammar{};
};

class IllegalEconomicsTable {
public:
    static std::optional<IllegalEconomicsTable> parse(const std::string& text);
    static std::optional<IllegalEconomicsTable> load(const std::string& path);
    std::size_t size() const { return rows_.size(); }
    const IllegalEconRow& operator[](std::size_t i) const { return rows_[i]; }
    const std::vector<IllegalEconRow>& rows() const { return rows_; }

private:
    std::vector<IllegalEconRow> rows_;
};

// All economy XTX tables, loaded (and de-obfuscated) from the game's Data dir in
// one shot — the full sub_5330C0 set incl. Land Value Reductions and both
// illegal tables (D14-2). `ok()` is true only if every table parsed.
struct EconomyTables {
    EconomicsTable economics;
    IntTable income_groups;    // 16 x 41
    IntTable running_costs;    // 16 x 8
    IntTable empty_land_cost;  // 16 x 1
    MarketShareTable market_share;
    IllegalEconomicsTable illegal_economics;  // 15 rows
    IntTable illegal_profit;   // 27 x 5 (row = NP/64, col = CC Grp)
    // {Fires, Bombs, Kills, Kidnaps, Robberies} block land-value hits.
    std::array<std::uint8_t, 5> land_value_reductions{};

    static std::optional<EconomyTables> load_from_dir(const std::string& data_dir);
};

}  // namespace goc::data
