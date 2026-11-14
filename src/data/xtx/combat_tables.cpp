#include "data/xtx/combat_tables.h"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>

#include "data/xtx/xtx.h"

namespace goc::data {
namespace {

// Tokenize into ints, skipping '#' comments to end-of-line and any non-numeric
// junk (the stock Hit Table's final int is clipped by the XTX trailer; the
// original int reader stops there too and the loader zero-fills).
std::vector<int> int_stream(const std::string& text) {
    std::vector<int> out;
    std::size_t i = 0;
    const std::size_t n = text.size();
    while (i < n) {
        const char c = text[i];
        if (c == '#') {
            while (i < n && text[i] != '\n') ++i;
        } else if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            std::size_t j = i + 1;
            while (j < n && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
            out.push_back(std::atoi(text.substr(i, j - i).c_str()));
            i = j;
        } else {
            ++i;
        }
    }
    return out;
}

// count line, then per row: length line + `length` values (pad 0 on truncation).
std::optional<std::vector<std::vector<int>>> parse_counted(const std::string& text,
                                                           std::size_t max_rows) {
    const std::vector<int> v = int_stream(text);
    if (v.empty()) return std::nullopt;
    std::size_t i = 0;
    const std::size_t rows = static_cast<std::size_t>(v[i++]);
    if (rows == 0 || rows > max_rows) return std::nullopt;
    std::vector<std::vector<int>> out;
    out.reserve(rows);
    for (std::size_t r = 0; r < rows; ++r) {
        if (i >= v.size()) return std::nullopt;
        const std::size_t len = static_cast<std::size_t>(v[i++]);
        if (len == 0 || len > 512) return std::nullopt;
        std::vector<int> row;
        row.reserve(len);
        for (std::size_t k = 0; k < len; ++k)
            row.push_back(i < v.size() ? v[i++] : 0);  // zero-fill clipped tail
        out.push_back(std::move(row));
    }
    return out;
}

std::optional<std::string> read_decoded(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                  std::istreambuf_iterator<char>()};
    std::vector<std::uint8_t> dec = xtx_decode(raw);
    return std::string(dec.begin(), dec.end());
}

}  // namespace

std::optional<HitDamageTables> HitDamageTables::parse(const std::string& hit_text,
                                                      const std::string& damage_text) {
    auto hit = parse_counted(hit_text, 32);
    auto dmg = parse_counted(damage_text, 32);
    if (!hit || !dmg) return std::nullopt;
    HitDamageTables t;
    t.hit_ = std::move(*hit);
    t.dmg_ = std::move(*dmg);
    return t;
}

std::optional<HitDamageTables> HitDamageTables::load_from_dir(const std::string& data_dir) {
    auto hit = read_decoded(data_dir + "/Hit Table.xtx");
    auto dmg = read_decoded(data_dir + "/Damage Table.xtx");
    if (!hit || !dmg) return std::nullopt;
    return parse(*hit, *dmg);
}

int HitDamageTables::hit(int row, int range_cells) const {
    if (row < 0 || static_cast<std::size_t>(row) >= hit_.size()) return 0;
    const auto& r = hit_[static_cast<std::size_t>(row)];
    if (range_cells < 0 || static_cast<std::size_t>(range_cells) >= r.size()) return 0;
    return r[static_cast<std::size_t>(range_cells)];
}

int HitDamageTables::damage(int row, int range_cells, int roll7) const {
    if (row < 0 || static_cast<std::size_t>(row) >= dmg_.size()) return 0;
    const auto& r = dmg_[static_cast<std::size_t>(row)];
    const std::size_t idx = static_cast<std::size_t>(8 * range_cells + (roll7 & 7));
    if (range_cells < 0 || idx >= r.size()) return 0;
    return r[idx];
}

std::optional<CrimeTable> CrimeTable::parse(const std::string& text) {
    CrimeTable t;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        // Strip trailing CR and inline "# type" comments.
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        // Tab-separated fields; rows start with the numeric order-time column.
        std::vector<std::string> f;
        std::string cur;
        for (char c : line) {
            if (c == '\t') {
                if (!cur.empty()) f.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) f.push_back(cur);
        if (f.size() < 11) continue;
        const auto num = [](const std::string& s) { return std::atoi(s.c_str()); };
        if (f[0].find_first_not_of("-0123456789 ") != std::string::npos) continue;
        CrimeRow r;
        r.order_time = num(f[0]);
        r.manpower = num(f[1]);
        r.max_manpower = num(f[2]);
        r.suspicion = num(f[3]);
        r.sentence = num(f[4]);
        r.investigation = num(f[5]);
        r.risk_public = num(f[6]);
        r.risk_private = num(f[7]);
        r.ai_priority = num(f[8]);
        r.crime = f[9];
        r.newspaper = f[10];
        t.rows_.push_back(std::move(r));
    }
    if (t.rows_.empty()) return std::nullopt;
    return t;
}

std::optional<CrimeTable> CrimeTable::load_from_dir(const std::string& data_dir) {
    auto text = read_decoded(data_dir + "/Crime.xtx");
    if (!text) return std::nullopt;
    return parse(*text);
}

}  // namespace goc::data
