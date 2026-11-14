// A lot's row in the shared business-kind index. Retail
// keeps one index over the Economics rows (game[623..630] = the group bases,
// game[632] the table) with the 15 illegal rows after them (game[614] =
// the legal count): 0x756FE0's 0x20 / 0x100 tints compare it to the legend's
// pick (L550-602), and vt+252 0x526A40 reads the row's name columns.
// By cell type: 1 empty land, 2 illegal (+84), 3 the business kind (vt+300),
// 6 warehouse, 7 the charity base + sub-kind, 8 the municipal base + sub-kind
// (+68), 9 interactive residential, 10 residential; anything else none.
#pragma once

#include <string>

#include "core/map/city_grid.h"
#include "data/xtx/xtx_tables.h"

namespace goc::core {

inline const char* illegal_row_name(int t) {
    static const char* const kNames[15] = {
        "Card Game", "Casino", "Counterfeit Press", "Dice Game",
        "Gambling Den", "Grifters", "Insider Trading", "Loan Shark",
        "Moonshine Still", "Numbers Racket", "Office", "Prizefight Ring",
        "Speakeasy", "Teamsters", "Whorehouse"};
    return (t >= 0 && t < 15) ? kNames[t] : "";
}

struct BusinessRows {
    int legal = 0;   // game[614]: the illegal rows start here
    int empty_land = -1, warehouse = -1, soup_kitchen = -1;
    int residential = -1, tenement = -1, city_hall = -1;

    static BusinessRows of(const data::EconomicsTable& t) {
        BusinessRows r;
        r.legal = static_cast<int>(t.size());
        for (int i = 0; i < r.legal; ++i) {
            const std::string& n = t[static_cast<std::size_t>(i)].name;
            if (n == "Empty Land") r.empty_land = i;
            else if (n == "Warehouse") r.warehouse = i;
            else if (n == "Soup kitchen") r.soup_kitchen = i;
            else if (n == "Residential") r.residential = i;
            else if (n == "Tenement block") r.tenement = i;
            else if (n == "City Hall") r.city_hall = i;
        }
        return r;
    }

    // `m` = a master cell. -1 = no row. A generated or authored premises
    // wins over the lot's type, as 0x526A40's type 2 / 4 family does.
    int row_of(const CityGrid& g, const Cell& m) const {
        const int t = static_cast<std::int8_t>(m.type);
        if (t < 1 || t > 10 || t == 5) return -1;
        if (m.premises && m.premises->ill_type <= 14)
            return legal + static_cast<int>(m.premises->ill_type);
        if (t == 2) return -1;
        if (m.biz_kind != 0x80 && static_cast<int>(m.biz_kind) < legal)
            return m.biz_kind;
        switch (t) {
            case 1: return empty_land;
            case 6: return warehouse;
            case 7: {
                const int sub = g.charity_subkind(m.fine_col, m.fine_row);
                return soup_kitchen >= 0 && sub >= 0 ? soup_kitchen + sub : -1;
            }
            case 8:
                return city_hall >= 0 && m.civic_kind != 0xFF
                           ? city_hall + m.civic_kind
                           : -1;
            case 9: return tenement;
            case 10: return residential;
            default: return -1;
        }
    }

    std::string name_of(const data::EconomicsTable& t, int row) const {
        if (row < 0) return {};
        if (row >= legal) return illegal_row_name(row - legal);
        return t[static_cast<std::size_t>(row)].name;
    }
};

}  // namespace goc::core
