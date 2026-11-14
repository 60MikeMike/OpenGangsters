#include "data/scenario/econ_state.h"

#include <cstring>

namespace goc::data {
namespace {

struct Cursor {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t c = 0;
    bool ok = true;

    std::uint8_t u8() {
        if (c + 1 > n) { ok = false; return 0; }
        return p[c++];
    }
    std::uint16_t u16() {
        if (c + 2 > n) { ok = false; return 0; }
        std::uint16_t v; std::memcpy(&v, p + c, 2); c += 2; return v;
    }
    std::int32_t i32() {
        if (c + 4 > n) { ok = false; return 0; }
        std::int32_t v; std::memcpy(&v, p + c, 4); c += 4; return v;
    }
    void skip(std::size_t k) {
        if (c + k > n) { ok = false; return; }
        c += k;
    }
};

}  // namespace

std::optional<EconState> EconState::parse_section1(const Bytes& payload,
                                                   bool save_dialect) {
    Cursor r{payload.data(), payload.size()};
    EconState st;

    const std::int32_t nrec = r.i32();
    if (!r.ok || nrec <= 0 || nrec > 4096) return std::nullopt;
    // 8 group counts + 8 group first-record indexes (storage order has grp
    // 3/4 swapped — un-swap on read).
    std::int32_t gc[8], gs[8];
    for (auto& v : gc) v = r.i32();
    for (auto& v : gs) v = r.i32();
    std::swap(gc[3], gc[4]);
    std::swap(gs[3], gs[4]);
    for (int i = 0; i < 8; ++i) {
        st.group_counts[static_cast<std::size_t>(i)] = gc[i];
        st.group_starts[static_cast<std::size_t>(i)] = gs[i];
    }
    r.skip(16);  // bank +0x84
    r.skip(16);  // bank +0x74

    // DELTA D9: save-dialect records carry a {u8 len; name}
    // prefix and 5 trailing {u8 len; bytes} grammar strings on BOTH kinds.
    const auto d9_prefix = [&]() {
        if (save_dialect) r.skip(r.u8());
    };
    const auto d9_suffix = [&]() {
        if (save_dialect)
            for (int k = 0; k < 5; ++k) r.skip(r.u8());
    };

    st.records.resize(static_cast<std::size_t>(nrec));
    for (auto& rec : st.records) {
        d9_prefix();
        // Stream layout per spec §4.2 (74 bytes).
        rec.profit_group = r.u8();
        r.u8();  // RunningCostGroup — parsed-but-dead in the original
        rec.lv_min = r.u8();
        rec.lv_max = r.u8();
        rec.setup_time_factor = r.u8();
        rec.protection = r.u16();
        rec.content = r.u8();
        rec.populace = r.u8();
        rec.produce = r.u8();
        rec.type = r.u8();
        rec.size = r.u8();
        r.u8();  // Clothes
        rec.inherent_costs = r.u8();
        rec.stock_value = r.u8();
        rec.inherent_profit = r.u8();
        rec.bref = r.u8();
        r.u8();  // Union
        r.skip(4);  // min/max police guard, min/max police patrol
        r.u8();  // FBI guard
        rec.capacity = r.u8();
        rec.group = r.u8();
        rec.city_capacity = r.i32();
        rec.cc_min = r.i32();
        rec.cc_max = r.i32();
        rec.number_present = r.i32();
        rec.float_max = r.i32();
        rec.setup_cost = r.i32();
        for (auto& w : rec.owned_per_gang) w = r.u16();
        r.skip(8);  // owner-slot spillover u16[4]
        rec.liquor = r.u8();
        rec.stolen = r.u8();
        rec.cfeit = r.u8();
        r.skip(2);  // Supplier, Consumer
        r.skip(2);  // MinProfitOut, MaxProfitOut
        rec.cc_trend_state = static_cast<std::int8_t>(r.u8());
        rec.cc_last_delta = static_cast<std::int8_t>(r.u8());
        d9_suffix();
        if (!r.ok) return std::nullopt;
    }

    r.i32();  // mgr+0x44 (0; consumer unknown)
    st.strength_pct = r.u8();

    auto read_table = [&](std::vector<std::vector<int>>& out) {
        const int cols = r.u8();
        out.assign(16, {});
        for (int row = 0; row < 16; ++row) {
            out[static_cast<std::size_t>(row)].resize(static_cast<std::size_t>(cols));
            for (int k = 0; k < cols; ++k) {
                out[static_cast<std::size_t>(row)][static_cast<std::size_t>(k)] =
                    static_cast<std::int16_t>(r.u16());  // signed cells (IG has negatives)
            }
        }
    };
    read_table(st.running_costs);
    read_table(st.income_groups);
    read_table(st.empty_land_cost);

    const int ms = r.u8();
    st.market_share.resize(static_cast<std::size_t>(ms));
    for (auto& v : st.market_share) v = r.u8();
    for (auto& v : st.land_value_reductions) v = r.u8();

    // Illegal economy part B: 15 x 40-byte record
    // bodies in stream order, then the 27x5 profit-ratio table (column-major).
    st.illegal_records.resize(15);
    for (IllegalRecord& rec : st.illegal_records) {
        d9_prefix();
        rec.profit_group = r.u8();
        rec.cc_group = r.u8();
        rec.rc_group = r.u8();
        rec.lv_min = r.u8();
        rec.lv_max = r.u8();
        rec.setup_weeks = r.u8();
        rec.content = r.u8();
        rec.populace = r.u8();
        rec.inherent_costs = r.u8();
        rec.stock_value = r.u8();
        rec.size = r.u8();
        rec.inherent_profit = r.u8();
        rec.bref = r.u8();
        rec.union_flag = r.u8();
        rec.capacity = r.u8();
        for (auto& v : rec.owned_per_gang) v = r.u16();
        for (auto& v : rec.owner_spill) v = r.u16();
        rec.setup_cost = r.u16();
        rec.number_present = r.u16();
        rec.liquor = r.u8();
        rec.stolen = r.u8();
        rec.counterfeit = r.u8();
        rec.supplier = r.u8();
        rec.consumer = r.u8();
        d9_suffix();
    }
    const std::int32_t prows = r.i32();
    const std::int32_t pcols = r.i32();
    // Both dims come off a corrupt-able stream — the element cap is
    // taken in 64 bits (an int32 product overflows, UB, and could wrap under
    // the cap into a giant assign outside the app's parse try-block), and
    // each dim is capped too (pcols 0 would otherwise let any prows through).
    constexpr std::int64_t kMaxCells = std::int64_t{1} << 20;
    if (!r.ok || prows < 0 || pcols < 0 || prows > kMaxCells ||
        pcols > kMaxCells ||
        static_cast<std::int64_t>(prows) * pcols > kMaxCells)
        return std::nullopt;
    st.illegal_profit.assign(static_cast<std::size_t>(prows),
                             std::vector<int>(static_cast<std::size_t>(pcols), 0));
    for (std::int32_t c = 0; c < pcols; ++c)        // column-major stream
        for (std::int32_t rr = 0; rr < prows; ++rr)
            st.illegal_profit[static_cast<std::size_t>(rr)][static_cast<std::size_t>(c)] =
                r.i32();

    if (!r.ok || r.c != r.n) return std::nullopt;  // spec: cursor-exact or fail
    return st;
}

}  // namespace goc::data
