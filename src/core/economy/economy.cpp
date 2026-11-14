#include "core/economy/economy.h"

#include <algorithm>

namespace goc::core {

void weekly_capacity_drift(data::EconState& state, IRng& rng) {
    for (data::EconRecord& r : state.records) {
        const int g = r.group;
        if (g != 0 && g != 1 && g != 4 && g != 7) continue;
        const int step = ((r.cc_min + r.cc_max) / 2 + 99) / 100;
        const int d = static_cast<int>(rng.next_u32() % 101u) - 50;
        const auto t = static_cast<std::int8_t>(d + r.cc_trend_state);
        r.cc_last_delta = t;
        if (t < 0) {
            r.city_capacity += step;
            --r.cc_trend_state;
        } else if (t > 0) {
            r.city_capacity -= step;
            ++r.cc_trend_state;
        }
    }
}

namespace {
inline int trunc16(long long v) { return static_cast<std::int16_t>(v); }
}  // namespace

// 0x627A20 BusinessCell_ComputeLegalIncome — exact i16 chain (05_economy
// §3.1): the engine stores the running value through a signed WORD after
// EVERY stage, so large businesses at high band wrap exactly like the
// original (e.g. 35000 -> -30536). `force` (the mid-LV value probe) skips the
// contraband conversion. NP<1 is clamped only as div-by-zero armor — the
// original never reaches NP==0 (builders keep NP >= 64).
int Economy::weekly_income(const BusinessContext& c, int* stolen_left,
                           int* cfeit_left, bool force) const {
    if (stolen_left) *stolen_left = c.stolen_stock;
    if (cfeit_left) *cfeit_left = c.cfeit_stock;
    if (!valid_kind(c.kind)) return 0;
    // 0x627A20's first early-out (`vt+0xC8(this) && !a3` -> income
    // 0, `this[46] = 0`) — a cell under works earns and fences nothing this
    // week (stocks untouched); the value probe (force) skips the gate. Its
    // `(vt+0x88(this) & 0xE0) != 0` arm (a booked shutdown/sale) is the
    // same early-out.
    if ((c.works_active || c.window_gated) && !force) return 0;
    const data::EconRecord& r = record(c.kind);
    const int band = band_of(c.land_value);
    const long long cc = r.city_capacity;
    long long np = r.number_present;
    if (np < 1) np = 1;
    const long long ig = table_at(st_.income_groups, band, r.profit_group);
    // scale*pct*IG*CC / (10000*NP): the original runs this stage through the
    // 64-bit __allmul/__alldiv pair, then truncates through the +0x5C word.
    const long long base =
        static_cast<long long>(c.scale) * c.manager_pct * ig * cc / (10000LL * np);
    int w = trunc16(base);
    w = trunc16(static_cast<long long>(w) + r.inherent_profit);
    // Contraband conversion (BEFORE strength scaling): counterfeit laundered
    // at $10/unit up to income/30 units, stolen fenced at $2/unit up to
    // income/6 units — each cap reads the CURRENT running word.
    // (0x627A20 @0x627B9C-0x627C21, settles 5.4): lim = (i16)w/30
    // (signed `cwd; idiv`) against the ZERO-EXTENDED stock; `stock > lim`
    // converts lim units (`w += 10*lim; stock -= lim`, 16-bit), else all of
    // the stock. No w > 0 guard: a negative word gives a negative lim, so
    // the loss deepens by 10*lim and the stock GROWS by -lim (same for the
    // /6, $2 stolen step).
    if (!force) {
        const int lim_c = w / 30;
        const int cf = static_cast<int>(c.cfeit_stock) > lim_c
                           ? lim_c
                           : static_cast<int>(c.cfeit_stock);
        w = trunc16(static_cast<long long>(w) + 10 * cf);
        if (cfeit_left) *cfeit_left = c.cfeit_stock - cf;
        const int lim_s = w / 6;
        const int stl = static_cast<int>(c.stolen_stock) > lim_s
                            ? lim_s
                            : static_cast<int>(c.stolen_stock);
        w = trunc16(static_cast<long long>(w) + 2 * stl);
        if (stolen_left) *stolen_left = c.stolen_stock - stl;
    }
    w = trunc16(static_cast<long long>(w) * c.economy_strength / 100);
    return w;
}

int Economy::weekly_cost(const BusinessContext& c) const {
    if (!valid_kind(c.kind)) return 0;
    const data::EconRecord& r = record(c.kind);
    const int band = band_of(c.land_value);
    const int rc = table_at(st_.running_costs, band, r.bref);
    // Market-share factor from the owner's live owned-count for this kind.
    int owned = 1;
    if (c.owner_slot >= 0 && c.owner_slot < 4) {
        owned = std::max<int>(1, r.owned_per_gang[static_cast<std::size_t>(c.owner_slot)]);
    }
    const int share = st_.market_factor(owned);  // %
    // 0x627C50 `if (vt+0xC8(this)) v5 = 0; else v5 = rec+66` — no
    // inherent cost while the cell is under works.
    const int ic = c.works_active ? 0 : r.inherent_costs;
    // i16 store through cell+0x5E (0x627C50).
    return trunc16(static_cast<long long>(share) * (rc + ic) / 100);
}

// 0x627DE0 BusinessCell_ComputeValue: the mid-LV probe runs the REAL income
// function with force=1 (no fencing, no occupier/works gate; its 0x627C50
// cost call on the same cell still drops IC under works) and the value floor
// hardcodes 8 lots for kind 9 (file row 9, the size-8 commercial) — every
// other kind uses its record Size (05_economy §3.3).
int Economy::value(const BusinessContext& c, int last_profit) const {
    if (!valid_kind(c.kind)) return 0;
    const data::EconRecord& r = record(c.kind);
    BusinessContext mid = c;
    mid.land_value = (r.lv_min + r.lv_max) >> 1;   // arithmetic shift halving
    const int norm =
        trunc16(static_cast<long long>(weekly_income(mid, nullptr, nullptr, true)) -
                weekly_cost(mid));
    const int band = band_of(c.land_value);
    const int lots = (c.kind == 9) ? 8 : r.size;
    // The floor is `size * 0x527530()` where 0x527530 returns the
    // PER-LOT 6*ELC/5 (truncated per lot, then multiplied) — identical for
    // stock ELC (40*(band+1)), different for authored tables whose 6*ELC
    // is not a multiple of 5.
    const long long floor_val =
        static_cast<long long>(lots) *
        (6LL * table_at(st_.empty_land_cost, band, 0) / 5);
    const long long profit_val = 3LL * (last_profit + 2LL * norm);
    return static_cast<int>(std::max(profit_val, floor_val));
}

BusinessResult Economy::evaluate(const BusinessContext& c) const {
    BusinessResult out;
    out.income = weekly_income(c, &out.stolen_left, &out.cfeit_left);
    out.cost = weekly_cost(c);
    out.profit = out.income - out.cost;
    out.value = value(c, out.profit);
    return out;
}

// ---- property & order-money quote family --------------------

// 0x527530 Property_QuoteEmptyLand: 6*ELC[band]/5.
int Economy::quote_empty_land(int land_value) const {
    return 6 * table_at(st_.empty_land_cost, band_of(land_value), 0) / 5;
}

// 0x52C8D0 Property_QuotePremises (vt+0xDC "special" gate picks the form).
int Economy::quote_premises(int land_value, bool special) {
    const int band = band_of(land_value);
    if (special) return (3 * (400 * (5 * band + 75) / 15) + 6000) >> 2;
    return 400 * (5 * band + 75) / 15 + 2000;
}

// 0x55EBF0 Property_QuoteSmallPremises.
int Economy::quote_small_premises(int land_value, bool special) {
    const int band = band_of(land_value);
    if (special) return (3 * (125 * (4 * band + 60) / 15) + 1500) >> 2;
    return 125 * (4 * band + 60) / 15 + 500;
}

// 0x55EC80 Property_QuoteCornerLot.
int Economy::quote_corner_lot(int land_value) {
    return 1250 * band_of(land_value) + 2500;
}

// 0x5294D0 estimator: the weekly-income ESTIMATE at a given LV. Legal rows
// (types 3/9): IP + IG[band][PG] (the decomp's 1e6*IG/1e6 stage is an
// identity). Illegal rows (type 2): IP + strength*IG[band][PG]/100 with the
// city strength byte (+0xA04). Types 6/7 estimate 0.
int Economy::quote_income_estimate(int type, int kind, int land_value) const {
    const int band = band_of(land_value);
    switch (type) {
        case 2: {
            if (!valid_illegal(kind)) return 0;
            const data::IllegalRecord& r =
                st_.illegal_records[static_cast<std::size_t>(kind)];
            const int ig = table_at(st_.income_groups, band, r.profit_group);
            return r.inherent_profit + st_.strength_pct * ig / 100;
        }
        case 3:
        case 9: {
            const int k = (type == 9) ? st_.group_starts[7] : kind;
            if (!valid_kind(k)) return 0;
            const data::EconRecord& r = record(k);
            return r.inherent_profit +
                   table_at(st_.income_groups, band, r.profit_group);
        }
        default:
            return 0;
    }
}

// 0x529680 estimator: the running-cost ESTIMATE: IC + RC[band][bref].
// ORIGINAL QUIRK (kept where mappable): for legal rows (cases 3/9) the IC
// byte is read from the CITY-INLINE ILLEGAL record area indexed by the
// LEGAL kind (city + 132*kind + 0xA75) — in-bounds only for kinds 0..14;
// beyond, the original consumes unrelated city bytes, which no data model
// can reproduce. The recode keeps exact aliasing for kinds 0..14 and uses
// the legal record's own IC (the intended read) for kinds >= 15.
int Economy::quote_cost_estimate(int type, int kind, int land_value) const {
    const int band = band_of(land_value);
    switch (type) {
        case 2: {
            if (!valid_illegal(kind)) return 0;
            const data::IllegalRecord& r =
                st_.illegal_records[static_cast<std::size_t>(kind)];
            return r.inherent_costs + table_at(st_.running_costs, band, r.bref);
        }
        case 3:
        case 9: {
            const int k = (type == 9) ? st_.group_starts[7] : kind;
            if (!valid_kind(k)) return 0;
            const data::EconRecord& r = record(k);
            const int ic =
                valid_illegal(k)
                    ? st_.illegal_records[static_cast<std::size_t>(k)]
                          .inherent_costs
                    : r.inherent_costs;
            return ic + table_at(st_.running_costs, band, r.bref);
        }
        default:
            return 0;
    }
}

// 0x5271C0 Property_QuoteOrderPrice — order-money quotes per setup type:
//   type 2 illegal: 3*(E + 4*(Em - Cm) - C)/4   (Press/Still: fixed form)
//   type 3 legal:   9*(E + 2*(Em - Cm) - C)/4
//   type 6 warehouse: (3*(400*(5*band+75)/15) + 6000)/4
//   type 7 charity: (band+15)*SetupCost[grp5start+kind]/15
//   type 9 residential: 12*(E + 2*(Em - Cm) - C)/4 on the tenement row
// E/C at the cell's LV, Em/Cm at the record's mid LV ((LVMin+LVMax)>>1);
// types 2/3/9 floor at the live cell value (vt+0xE0(15)).
int Economy::quote_order_money(int type, int kind, int land_value,
                               int cell_value) const {
    const int band = band_of(land_value);
    switch (type) {
        case 2: {
            if (kind == 2 || kind == 8)   // Counterfeit Press / Moonshine Still
                return 200 * (5 * band + 75) / 15 + 2000;
            if (!valid_illegal(kind)) return -1;
            const data::IllegalRecord& r =
                st_.illegal_records[static_cast<std::size_t>(kind)];
            const int mid = (r.lv_min + r.lv_max) >> 1;
            const int q = (3 * (quote_income_estimate(2, kind, land_value) +
                                4 * (quote_income_estimate(2, kind, mid) -
                                     quote_cost_estimate(2, kind, mid)) -
                                quote_cost_estimate(2, kind, land_value))) >>
                          2;
            return cell_value > q ? cell_value : q;
        }
        case 3: {
            if (!valid_kind(kind)) return -1;
            const data::EconRecord& r = record(kind);
            const int mid = (r.lv_min + r.lv_max) >> 1;
            const int q = (9 * (quote_income_estimate(3, kind, land_value) +
                                2 * (quote_income_estimate(3, kind, mid) -
                                     quote_cost_estimate(3, kind, mid)) -
                                quote_cost_estimate(3, kind, land_value))) >>
                          2;
            return cell_value > q ? cell_value : q;
        }
        case 6:
            return (3 * (400 * (5 * band + 75) / 15) + 6000) >> 2;
        case 7: {
            // grp5-relative charity sub-kind; the original's u8 index sum.
            const int k = st_.group_starts[5] + kind;
            if (!valid_kind(k)) return -1;
            return (band + 15) * record(k).setup_cost / 15;
        }
        case 9: {
            const int k = st_.group_starts[7];
            if (!valid_kind(k)) return -1;
            const data::EconRecord& r = record(k);
            const int mid = (r.lv_min + r.lv_max) >> 1;
            const int q = (12 * (quote_income_estimate(9, kind, land_value) +
                                 2 * (quote_income_estimate(9, kind, mid) -
                                      quote_cost_estimate(9, kind, mid)) -
                                 quote_cost_estimate(9, kind, land_value))) >>
                          2;
            return cell_value > q ? cell_value : q;
        }
        default:
            return -1;
    }
}

namespace {
inline int i16(long long v) { return static_cast<std::int16_t>(v); }
}  // namespace

// sub_6ED5C0 exact integer path. The engine stores
// through WORD fields, so every stage truncates to signed 16-bit — including the
// genuine Casino band-15 overflow (35000 -> -30536) which ships in the original.
int Economy::illegal_income(const IllegalContext& c, int* liquor_left) const {
    if (liquor_left) *liquor_left = c.liquor_stock < 0 ? 0 : c.liquor_stock;
    if (!valid_illegal(c.type)) return 0;
    if (c.hq_hosted || c.being_setup) return 0;   // §4 guard: HQ/status earn nothing
    const data::IllegalRecord& rec = st_.illegal_records[static_cast<std::size_t>(c.type)];
    const int band = band_of(c.land_value);
    const long long ig = table_at(st_.income_groups, band, rec.profit_group);
    const long long pr = st_.illegal_pr(c.type, c.np_override);
    int w = i16(static_cast<long long>(c.size) * c.skill * pr * ig / 1000000);
    w = i16(static_cast<long long>(w) * st_.strength_pct / 100);
    w = i16(static_cast<long long>(w) + rec.inherent_profit);
    if (c.type != 2 && c.type != 8 && c.type != 10)   // not Press/Still/Office
        w = i16(static_cast<long long>(w) + c.takings);
    if (c.type == 12 && c.liquor_stock >= 0) {        // Speakeasy liquor cap
        if (c.liquor_stock > w) {
            if (liquor_left) *liquor_left = c.liquor_stock - w;
        } else {
            w = c.liquor_stock;
            if (liquor_left) *liquor_left = 0;
        }
    }
    return w;
}

// sub_6ED7A0 with the original's market-share
// quirk: the owned-count comes from the LEGAL record array indexed by the
// ILLEGAL type id.
int Economy::illegal_cost(const IllegalContext& c) const {
    if (!valid_illegal(c.type)) return 0;
    const data::IllegalRecord& rec = st_.illegal_records[static_cast<std::size_t>(c.type)];
    const int band = band_of(c.land_value);
    const int rc = table_at(st_.running_costs, band, rec.bref);
    const int ic = c.being_setup ? 0 : rec.inherent_costs;
    int mult = 100;
    if (c.front_owner >= 0 && c.front_owner < 4 &&
        static_cast<std::size_t>(c.type) < st_.records.size()) {
        const data::EconRecord& legal = st_.records[static_cast<std::size_t>(c.type)];
        int owned = legal.owned_per_gang[static_cast<std::size_t>(c.front_owner)];
        if (owned) --owned;
        if (owned >= static_cast<int>(st_.market_share.size()) &&
            !st_.market_share.empty())
            owned = static_cast<int>(st_.market_share.size()) - 1;
        if (!st_.market_share.empty() && owned >= 0)
            mult = st_.market_share[static_cast<std::size_t>(owned)];
    }
    return i16(static_cast<long long>(mult) * (rc + ic) / 100);
}

IllegalResult Economy::evaluate_illegal(const IllegalContext& c) const {
    IllegalResult out;
    out.income = illegal_income(c, &out.liquor_stock);
    out.cost = illegal_cost(c);
    out.profit = i16(static_cast<long long>(out.income) - out.cost);
    return out;
}

}  // namespace goc::core
