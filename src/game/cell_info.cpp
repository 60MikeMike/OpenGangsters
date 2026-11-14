#include "game/cell_info.h"

#include <cstdio>

namespace goc::game {
using goc::core::Cell;
using goc::core::CityGrid;

std::string format_money(long long amount) {
    const bool neg = amount < 0;
    // Negate through unsigned-safe widening (-LLONG_MIN is UB but never
    // reachable from game values).
    long long v = neg ? -amount : amount;
    char digits[24];
    int nd = std::snprintf(digits, sizeof(digits), "%lld", v);
    std::string grouped;
    for (int i = 0; i < nd; ++i) {
        if (i > 0 && (nd - i) % 3 == 0) grouped.push_back(',');
        grouped.push_back(digits[i]);
    }
    return (neg ? "-$" : "$") + grouped;
}

std::string security_label(int t) {
    if (t <= 0) return "None";
    if (t <= 4) return "Low";
    if (t <= 8) return "Medium";
    if (t <= 14) return "High";
    return "Very High";
}

const Cell* resolve_master(const CityGrid& grid, const Cell& cell) {
    if (cell.master_col == 0xFFFF || cell.master_row == 0xFFFF) return &cell;
    const Cell* m = grid.at(cell.master_col, cell.master_row);
    return m ? m : &cell;
}

// Illegal-business display names, index = CellPremises::ill_type (the
// section-1 part-B type order, econ_state.h).
const char* illegal_name(int t) {
    static const char* kNames[15] = {
        "Card Game", "Casino", "Counterfeit Press", "Dice Game",
        "Gambling Den", "Grifters", "Insider Trading", "Loan Shark",
        "Moonshine Still", "Numbers Racket", "Office", "Prizefight Ring",
        "Speakeasy", "Teamsters", "Whorehouse"};
    return (t >= 0 && t < 15) ? kNames[t] : "Business";
}

std::optional<CellInfo> make_cell_info(const CityGrid& grid,
                                       const goc::data::EconomicsTable& econ,
                                       int fine_col, int fine_row,
                                       const goc::core::Economy* eco) {
    if (fine_col < 0 || fine_row < 0) return std::nullopt;
    const Cell* cell = grid.at(static_cast<std::uint32_t>(fine_col),
                               static_cast<std::uint32_t>(fine_row));
    if (cell == nullptr) return std::nullopt;  // outside the city limit
    cell = resolve_master(grid, *cell);

    CellInfo info;
    info.type = cell->kind_code;

    // populate() short-circuit types (panel one-liners; no business data) -
    // the sub_6B10A0 type dispatch (spec §1.8). Dispatch type == kind code on
    // stock scenes (probe census: type n <-> kind_code n for 1..13).
    switch (cell->type) {
        case 10: info.type_text = "This is outside the city limit!"; return info;
        case 8:  info.type_text = "Municipal building - You cannot make money here."; return info;
        case 12:
        case 13: info.type_text = "It's just an alley boss."; return info;
        case 6:  // warehouse compound (original kind-6 one-liner, spec §1.8)
            info.kind_name = "Warehouse";
            info.type_text = "Just looks like a warehouse boss.";
            return info;
        case 7: {  // charity (soup kitchen / church / orphanage)
            // The classifier splits the popup line — the retail
            // popup text builder 0x6B1840 carries the kitchen string
            // verbatim; kitchens are the one purchasable charity kind.
            const int sub =
                grid.charity_subkind(cell->fine_col, cell->fine_row);
            if (sub == 0) {
                info.kind_name = "Soup kitchen";
                info.type_text = cell->runner_gang >= 0
                                     ? "Our soup kitchen - the locals "
                                       "appreciate it."
                                     : "It's just a soup kitchen boss.";
            } else {
                info.kind_name = "Charity";
                info.type_text = "A charitable institution.";
            }
            return info;
        }
        case 2:
        case 4: {
            // Building family: the HQ offices + special buildings carry a
            // baked premises instance whose illegal type names the card.
            if (cell->premises && cell->premises->ill_type <= 14) {
                if (cell->premises->ill_type == 10) {
                    info.kind_name = "Gang Headquarters";
                    info.type_text = "The outfit runs its operation from here.";
                } else {
                    info.kind_name = illegal_name(cell->premises->ill_type);
                    info.type_text = "An illegal operation.";
                }
            } else {
                info.kind_name = "Building";
                info.type_text = "Just looks like a warehouse boss.";
            }
            return info;
        }
        default: break;
    }
    if (cell->cls == goc::core::CellClass::Road) {
        info.kind_name = "Street";
        info.type_text = "Just a city street.";
        return info;
    }
    if (cell->cls == goc::core::CellClass::Lot) {
        info.kind_name = "Vacant Lot";
        info.type_text = "Empty land - ripe for development.";
        return info;
    }
    if (!cell->is_business()) {
        info.type_text = "Nothing of interest here.";
        return info;
    }

    info.is_business = true;
    const bool has_kind = cell->biz_kind != 0x80 && cell->biz_kind < econ.size();
    info.kind_name = has_kind ? econ[cell->biz_kind].name : "(no business)";
    info.empty = !has_kind;
    info.bankrupt = cell->biz_till < 0;
    info.profit = cell->biz_profit;
    if (has_kind && eco != nullptr && eco->valid_kind(cell->biz_kind)) {
        // Real value formula at this block's land value, baked profit as lastProfit.
        goc::core::BusinessContext ctx;
        ctx.kind = cell->biz_kind;
        ctx.land_value = cell->land_value;
        info.value = eco->value(ctx, cell->biz_profit);
    } else {
        info.value = has_kind ? econ[cell->biz_kind].setup_cost : 0;  // fallback
    }
    info.security = 0;  // runtime-only; 0 at load is faithful
    info.security_text = security_label(info.security);
    return info;
}

}  // namespace goc::game
