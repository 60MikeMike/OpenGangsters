// Combat balance tables:
//   Data/Hit Table.xtx    — 9 weapon rows x 8 range columns, base hit %.
//   Data/Damage Table.xtx — 8 weapon rows x 56 values; idx = 8*range + rand(0..7),
//                           value = wound class (1 winded .. 4 dead; 3/4 kill).
//   Data/Crime.xtx        — 61 rows keyed by order type (suspicion/sentence/
//                           investigation/risk/AI priority + strings).
// File grammar: '#' comment lines; Hit/Damage = count line then per row a length
// line + that many ints (loader sub_5A8200); Crime = TSV rows (parser sub_4A5290).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace goc::data {

class HitDamageTables {
public:
    static std::optional<HitDamageTables> parse(const std::string& hit_text,
                                                const std::string& damage_text);
    // Loads + XTX-decodes "Hit Table.xtx" and "Damage Table.xtx" from data_dir.
    static std::optional<HitDamageTables> load_from_dir(const std::string& data_dir);

    // Base hit % (sub_5A80A0 semantics): 0 when row < 0 or range out of bounds.
    int hit(int row, int range_cells) const;
    // Damage wound class (sub_5A8140 semantics): row[8*range + roll7]; 0 = none.
    int damage(int row, int range_cells, int roll7) const;

    std::size_t hit_rows() const { return hit_.size(); }
    std::size_t damage_rows() const { return dmg_.size(); }

private:
    std::vector<std::vector<int>> hit_;  // 9 x 8
    std::vector<std::vector<int>> dmg_;  // 8 x 56
};

struct CrimeRow {
    int order_time = 0;      // 12000 = all week
    int manpower = 0;
    int max_manpower = 0;
    int suspicion = 0;       // crime event weight (+0x0C)
    int sentence = 0;        // court sentencing weight (+0x0D)
    int investigation = 0;   // grace countdown (+0x0F)
    int risk_public = 0;
    int risk_private = 0;
    int ai_priority = 0;     // lower = scarier ("Don't Mess!")
    std::string crime;       // "kill", "extort", ... ("0" = none)
    std::string newspaper;   // "murder", ... ("0" = none)
};

class CrimeTable {
public:
    static std::optional<CrimeTable> parse(const std::string& text);
    static std::optional<CrimeTable> load_from_dir(const std::string& data_dir);

    std::size_t size() const { return rows_.size(); }
    const CrimeRow& operator[](std::size_t order_type) const { return rows_[order_type]; }

private:
    std::vector<CrimeRow> rows_;  // 61 rows; index == order type id
};

}  // namespace goc::data
