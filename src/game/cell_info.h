// Click-to-panel data assembly (P2 selection spec).
// Joins the core CityGrid cell with the Economics table into the fields the text info
// panel shows, mirroring the original BizPanel::populate (sub_6B10A0) short-circuits.
#pragma once

#include <optional>
#include <string>

#include "core/economy/economy.h"
#include "core/map/city_grid.h"
#include "data/xtx/xtx_tables.h"

namespace goc::game {

struct CellInfo {
    std::string kind_name;      // economics row name, or a type one-liner
    int value = 0;              // $ — economy value formula when available, else setup cost
    int profit = 0;             // $/week, signed (baked from section 2)
    int security = 0;           // tier 0..15+ (P2: 0 at load — runtime-only)
    int type = 0;               // cell kind code (panel +0x1B0 semantics)
    std::string type_text;      // one-liner for non-business types
    std::string security_text;  // None/Low/Medium/High/Very High
    // Universal ownership (World::owner_at): "<name>" or "<name> (defiant)".
    // Filled by the app after make_cell_info; empty = no owner to show.
    std::string owner_text;
    bool is_business = false;
    bool bankrupt = false;
    bool empty = false;
};

// Follow a secondary cell's master link within its 5x5 block (sub_5C4610 types 3/9).
const goc::core::Cell* resolve_master(const goc::core::CityGrid& grid,
                                      const goc::core::Cell& cell);

// nullopt when (fine_col,fine_row) is outside the grid ("outside the city limit").
// `eco` (optional) enables the real business-value formula (sub_627DE0) evaluated at
// the cell's block land value with the baked profit as lastProfit.
std::optional<CellInfo> make_cell_info(const goc::core::CityGrid& grid,
                                       const goc::data::EconomicsTable& econ,
                                       int fine_col, int fine_row,
                                       const goc::core::Economy* eco = nullptr);

std::string format_money(long long amount);  // "-$1,234,567" (port of sub_6A3C50)
std::string security_label(int tier);

}  // namespace goc::game
