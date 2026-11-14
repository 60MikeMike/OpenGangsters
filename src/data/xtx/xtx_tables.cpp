#include "data/xtx/xtx_tables.h"

#include <array>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

#include "data/xtx/xtx.h"

namespace goc::data {
namespace {

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : line) {
        if (ch == '\t') { out.push_back(cur); cur.clear(); }
        else if (ch != '\r') { cur.push_back(ch); }
    }
    out.push_back(cur);
    return out;
}

std::string trim(const std::string& s) {
    std::size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    std::size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

int to_int(const std::string& s) {
    try { return std::stoi(trim(s)); } catch (...) { return 0; }
}

bool is_comment_or_blank(const std::string& line) {
    std::string t = trim(line);
    return t.empty() || t[0] == '#';
}

// A data row for the numeric tables = a line whose first non-space char is a digit or '-'.
bool is_num_row(const std::string& line) {
    std::string t = trim(line);
    if (t.empty() || t[0] == '#') return false;
    return std::isdigit(static_cast<unsigned char>(t[0])) || t[0] == '-';
}

bool is_int_token(const std::string& t) {
    if (t.empty()) return false;
    return std::isdigit(static_cast<unsigned char>(t[0])) || t[0] == '-';
}

std::vector<int> parse_ints(const std::string& line) {
    std::vector<int> v;
    for (const std::string& tok : split_tabs(line)) {
        std::string t = trim(tok);
        if (t.empty()) continue;
        if (t[0] == '#') break;  // trailing comment column
        if (is_int_token(t)) v.push_back(to_int(t));
    }
    return v;
}

}  // namespace

std::optional<EconomicsTable> EconomicsTable::parse(const std::string& text) {
    // Collect all lines up front: the column-header comment sits INSIDE group
    // 0's section (after the totals line and group 0's count row), so the data
    // walk must restart from the top once the header is found.
    std::vector<std::string> lines;
    {
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) lines.push_back(std::move(line));
    }

    // 1) Find the header row: it contains "bref" and "Gp".
    std::map<std::string, std::size_t> col;
    for (const std::string& line : lines) {
        if (line.find("bref") != std::string::npos && line.find("Gp") != std::string::npos) {
            auto toks = split_tabs(line);
            for (std::size_t i = 0; i < toks.size(); ++i) {
                std::string k = trim(toks[i]);
                if (!k.empty() && k != "#") col[k] = i;
            }
            break;
        }
    }
    if (col.find("bref") == col.end() || col.find("Gp") == col.end()) return std::nullopt;

    auto get = [&](const std::vector<std::string>& f, const char* name) -> int {
        auto it = col.find(name);
        if (it == col.end() || it->second >= f.size()) return 0;
        return to_int(f[it->second]);
    };
    auto get_str = [&](const std::vector<std::string>& f, const char* name) -> std::string {
        auto it = col.find(name);
        if (it == col.end() || it->second >= f.size()) return "";
        return trim(f[it->second]);
    };

    // 2) Data rows: non-comment lines whose first field is a business name.
    // Numeric 2-token rows are the group-section headers {typeCount, groupId}
    // (the very first one is the file totals {171, 8}); the loader 0x46E7D0
    // stamps the current group id onto every record it reads (14 §2 / 05 §2.1).
    EconomicsTable tbl;
    bool seen_totals = false;
    int cur_group = 0;
    for (const std::string& line : lines) {
        if (is_comment_or_blank(line)) continue;
        auto f = split_tabs(line);
        if (f.empty()) continue;
        std::string name = trim(f[0]);
        if (name.empty()) continue;               // section-count rows have empty col 0
        // A real business row: col 0 is a name (has letters), and a Gp value exists.
        bool has_alpha = false;
        for (char ch : name) if (std::isalpha(static_cast<unsigned char>(ch))) { has_alpha = true; break; }
        if (!has_alpha) {
            // Group-count row, e.g. "117\t0" ({typeCount, groupId}); the first
            // numeric pair in the file is the totals line "171\t8".
            std::vector<int> ints = parse_ints(line);
            if (ints.size() == 2) {
                if (!seen_totals) seen_totals = true;
                else cur_group = ints[1];
            }
            continue;
        }

        EconomicsRow row;
        row.name = name;
        row.group = cur_group;
        row.profit_group = get(f, "Gp");
        row.city_capacity = get(f, "CC");
        row.cc_min = get(f, "CC Min");
        row.cc_max = get(f, "CC Max");
        row.number_present = get(f, "NP");
        row.rc_group = get(f, "RC");
        row.lv_min = get(f, "LV Min");
        row.lv_max = get(f, "LV Max");
        row.setup_time = get(f, "Time");
        row.float_max = get(f, "Ft Max");
        row.protection = get(f, "PR");
        row.content = get(f, "CT");
        row.populace = get(f, "Pop");
        row.produce = get(f, "Prod");
        row.type = get(f, "Type");
        row.size = get(f, "Size");
        row.clothes = get(f, "Clothes");
        row.inherent_costs = get(f, "IC");
        row.stock_value = get(f, "SV");
        row.inherent_profit = get(f, "IP");
        row.bref = get(f, "bref");
        row.setup_cost = get(f, "Set up");
        row.union_flag = get(f, "Union");
        row.min_police_guard = get(f, "mn Pl G");
        row.max_police_guard = get(f, "mx Pl G");
        row.min_police_patrol = get(f, "mn Pl P");
        row.max_police_patrol = get(f, "mx Pl P");
        row.fbi_guard = get(f, "FBI Grd");
        row.capacity = get(f, "Capacit");
        row.liquor = get(f, "Liquor");
        row.stolen = get(f, "Stolen");
        row.cfeit = get(f, "C.feit");
        row.supplier = get(f, "S.plier");
        row.consumer = get(f, "Consumer");
        row.min_profit_out = get(f, "Mn POut");
        row.max_profit_out = get(f, "Mx POut");
        row.grammar[0] = get_str(f, "An");
        row.grammar[1] = get_str(f, "The");
        row.grammar[2] = get_str(f, "At the");
        row.grammar[3] = get_str(f, "Of the");
        row.grammar[4] = get_str(f, "On the");
        tbl.rows_.push_back(std::move(row));
    }
    if (tbl.rows_.empty()) return std::nullopt;
    return tbl;
}

std::optional<EconomicsTable> EconomicsTable::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return parse(text);
}

std::optional<IntTable> IntTable::parse(const std::string& text, int expected_cols) {
    std::istringstream in(text);
    std::string line;
    IntTable t;
    // The original grammar opens every table with a lone count line (u32
    // colCount/groupCount) before the 16 fixed rows. Skip exactly ONE leading
    // single-int line — including for 1-column tables: Empty Land Cost's count
    // line "1" was previously kept as row 0, shifting every band (D14-1).
    bool skipped_count = false;
    while (std::getline(in, line)) {
        if (!is_num_row(line)) continue;
        std::vector<int> row = parse_ints(line);
        if (row.empty()) continue;
        if (!skipped_count && t.rows_.empty() && row.size() == 1) {
            skipped_count = true;
            continue;
        }
        if (expected_cols > 0 && static_cast<int>(row.size()) != expected_cols) continue;
        t.rows_.push_back(std::move(row));
    }
    if (t.rows_.empty()) return std::nullopt;
    return t;
}

std::optional<IntTable> IntTable::load(const std::string& path, int expected_cols) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return parse(text, expected_cols);
}

std::optional<MarketShareTable> MarketShareTable::parse(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    MarketShareTable t;
    while (std::getline(in, line)) {
        if (!is_num_row(line)) continue;
        std::vector<int> row = parse_ints(line);
        if (row.size() == 1) continue;      // the leading "40" count line
        if (row.size() >= 2) t.factor_.push_back(row[1]);  // {owned, factor}
    }
    if (t.factor_.empty()) return std::nullopt;
    return t;
}

std::optional<MarketShareTable> MarketShareTable::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return parse(text);
}

int MarketShareTable::factor(int owned) const {
    if (factor_.empty()) return 100;
    if (owned < 1) owned = 1;
    std::size_t i = static_cast<std::size_t>(owned - 1);
    if (i >= factor_.size()) i = factor_.size() - 1;
    return factor_[i];
}

// Illegal Economics: token-order parse (the original reader 0x4FB0E0 walks
// sequential tokens; the stock file's name column has a variable tab count,
// so header-position mapping would mis-align — unlike the legal table).
std::optional<IllegalEconomicsTable> IllegalEconomicsTable::parse(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    IllegalEconomicsTable tbl;
    while (std::getline(in, line)) {
        if (is_comment_or_blank(line)) continue;
        auto f = split_tabs(line);
        if (f.empty()) continue;
        std::string name = trim(f[0]);
        bool has_alpha = false;
        for (char ch : name) if (std::isalpha(static_cast<unsigned char>(ch))) { has_alpha = true; break; }
        if (!has_alpha) continue;   // header/count rows

        // 21 numeric tokens in file order, then the 5 grammar strings.
        IllegalEconRow row;
        row.name = name;
        std::array<int*, 21> slots = {
            &row.profit_group, &row.cc_group, &row.rc_group, &row.lv_min,
            &row.lv_max, &row.setup_weeks, &row.content, &row.populace,
            &row.inherent_costs, &row.stock_value, &row.size,
            &row.inherent_profit, &row.bref, &row.setup_cost, &row.union_flag,
            &row.capacity, &row.liquor, &row.stolen, &row.cfeit,
            &row.supplier, &row.consumer};
        std::size_t ni = 0, gi = 0;
        for (std::size_t i = 1; i < f.size(); ++i) {
            std::string t = trim(f[i]);
            if (t.empty()) continue;
            if (ni < slots.size()) {
                if (!is_int_token(t)) break;   // malformed row: stop
                *slots[ni++] = to_int(t);
            } else if (gi < row.grammar.size()) {
                row.grammar[gi++] = t;
            }
        }
        if (ni == slots.size()) tbl.rows_.push_back(std::move(row));
    }
    if (tbl.rows_.empty()) return std::nullopt;
    return tbl;
}

std::optional<IllegalEconomicsTable> IllegalEconomicsTable::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return parse(text);
}

namespace {
std::optional<std::string> read_xtx_text(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(f)),
                                  std::istreambuf_iterator<char>());
    std::vector<std::uint8_t> dec = xtx_decode(raw);
    return std::string(dec.begin(), dec.end());
}

// Land Value Reductions.xtx: one data line of 5 u8 tokens
// {Fires, Bombs, Kills, Kidnaps, Robberies} (loader 0x46EDF0).
std::optional<std::array<std::uint8_t, 5>> parse_lvr(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        std::vector<int> v = parse_ints(line);
        if (v.size() >= 5) {
            std::array<std::uint8_t, 5> out{};
            for (int i = 0; i < 5; ++i)
                out[static_cast<std::size_t>(i)] =
                    static_cast<std::uint8_t>(v[static_cast<std::size_t>(i)]);
            return out;
        }
    }
    return std::nullopt;
}
}  // namespace

std::optional<EconomyTables> EconomyTables::load_from_dir(const std::string& data_dir) {
    auto etxt = read_xtx_text(data_dir + "/Economics.xtx");
    auto igtxt = read_xtx_text(data_dir + "/Income Groups.xtx");
    auto rctxt = read_xtx_text(data_dir + "/RunningCosts.xtx");
    auto eltxt = read_xtx_text(data_dir + "/Empty Land Cost.xtx");
    auto mstxt = read_xtx_text(data_dir + "/Market Share.xtx");
    auto ietxt = read_xtx_text(data_dir + "/Illegal Economics.xtx");
    auto iptxt = read_xtx_text(data_dir + "/Illegal Profit.xtx");
    auto lvtxt = read_xtx_text(data_dir + "/Land Value Reductions.xtx");
    if (!etxt || !igtxt || !rctxt || !eltxt || !mstxt || !ietxt || !iptxt || !lvtxt)
        return std::nullopt;

    auto econ = EconomicsTable::parse(*etxt);
    auto ig = IntTable::parse(*igtxt, 41);
    auto rc = IntTable::parse(*rctxt, 8);
    auto el = IntTable::parse(*eltxt, 1);
    auto ms = MarketShareTable::parse(*mstxt);
    auto ie = IllegalEconomicsTable::parse(*ietxt);
    auto ip = IntTable::parse(*iptxt, 5);
    auto lv = parse_lvr(*lvtxt);
    if (!econ || !ig || !rc || !el || !ms || !ie || !ip || !lv) return std::nullopt;

    EconomyTables t;
    t.economics = std::move(*econ);
    t.income_groups = std::move(*ig);
    t.running_costs = std::move(*rc);
    t.empty_land_cost = std::move(*el);
    t.market_share = std::move(*ms);
    t.illegal_economics = std::move(*ie);
    t.illegal_profit = std::move(*ip);
    t.land_value_reductions = *lv;
    return t;
}

}  // namespace goc::data
