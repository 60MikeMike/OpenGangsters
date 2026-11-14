#include "core/fire/appearance_gen.h"

#include <algorithm>
#include <cstring>

namespace goc::core {
namespace {

// Cursor over the locations.dat byte stream (grammar as assets/locations_dat).
struct Cur {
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
        std::uint16_t v;
        std::memcpy(&v, p + c, 2);
        c += 2;
        return v;
    }
    std::int32_t i32() {
        if (c + 4 > n) { ok = false; return 0; }
        std::int32_t v;
        std::memcpy(&v, p + c, 4);
        c += 4;
        return v;
    }
    void skip(std::size_t k) {
        if (c + k > n) { ok = false; return; }
        c += k;
    }
};

// Skip one 52-byte-template staggered grid: {i32 cols, i32 rows, i32 flat[
// cols*rows - (cols+1)/2]} (even columns carry rows-1 entries).
bool skip_grid(Cur& r) {
    const std::int32_t cols = r.i32();
    const std::int32_t rows = r.i32();
    if (!r.ok || cols < 0 || rows < 0 || cols > 64 || rows > 64) return false;
    const std::int64_t flat =
        static_cast<std::int64_t>(cols) * rows - (cols + 1) / 2;
    r.skip(4ull * static_cast<std::size_t>(flat < 0 ? 0 : flat));
    return r.ok;
}

// The index-0-skip pick quirk (17 §4.13/§4.14): lut[1 + rng % (n-1)].
std::uint16_t pick_lut(const std::vector<std::uint16_t>& lut, IRng& rng,
                       std::uint16_t fallback) {
    if (lut.empty()) return fallback;
    if (lut.size() == 1) return lut[0];
    return lut[1 + rng.next_u32() % (lut.size() - 1)];
}

std::uint16_t pick_tab(const std::vector<std::uint16_t>& tab, IRng& rng,
                       std::uint16_t fallback) {
    if (tab.empty()) return fallback;
    return tab[rng.next_u32() % tab.size()];
}

}  // namespace

std::optional<AppearanceRegistry> AppearanceRegistry::parse_locations(
    const std::vector<std::uint8_t>& bytes) {
    Cur r{bytes.data(), bytes.size()};
    AppearanceRegistry reg;

    const std::int32_t nA = r.i32();          // leading dword bank
    if (!r.ok || nA < 0 || nA > 4096) return std::nullopt;
    r.skip(4ull * static_cast<std::size_t>(nA));

    const std::uint16_t nT = r.u16();         // 52-byte TileGroup templates
    for (std::uint16_t i = 0; i < nT && r.ok; ++i) {
        for (int v = 0; v < 4; ++v)
            if (!skip_grid(r)) return std::nullopt;
        r.u8();                               // roof sprite id
    }

    const std::uint16_t nG = r.u16();         // rec20 Template records
    reg.templates.resize(nG);
    for (std::uint16_t i = 0; i < nG && r.ok; ++i) {
        AppearanceTemplate& t = reg.templates[i];
        const std::uint8_t vn = r.u8();
        t.variants.resize(vn);
        for (std::uint8_t k = 0; k < vn; ++k) t.variants[k] = r.u8();
        t.base = r.u16();
        r.skip(4 + 2 + 2 + 1);                // +0xA u32, +0xE u16, +0x10 u16, +0x12 u8
    }

    const std::uint8_t nR = r.u8();           // rec24 tile-choice groups
    reg.groups.resize(nR);
    for (std::uint8_t i = 0; i < nR && r.ok; ++i) {
        AppearanceGroup& g = reg.groups[i];
        for (int k = 0; k < 3; ++k) {
            const std::uint8_t cnt = r.u8();
            auto& tab = (k == 0) ? g.tab0 : (k == 1 ? g.tab1 : g.tab2);
            tab.resize(cnt);
            for (std::uint8_t j = 0; j < cnt; ++j) tab[j] = r.u16();
        }
    }

    for (int k = 0; k < 3 && r.ok; ++k) {     // 3 x 32-byte record banks
        const std::int32_t cnt = r.i32();
        if (cnt < 0 || cnt > (1 << 20)) return std::nullopt;
        auto& bank = (k == 0) ? reg.bank_a : (k == 1 ? reg.bank_b : reg.bank_c);
        bank.resize(static_cast<std::size_t>(cnt));
        for (auto& rec : bank)
            for (auto& w : rec) w = r.u16();
    }
    r.skip(2 * 4);                            // specials 537..540

    for (int k = 0; k < 3 && r.ok; ++k) {     // LUT A / B / C word tables
        const std::int32_t cnt = r.i32();
        if (cnt < 0 || cnt > (1 << 20)) return std::nullopt;
        if (k < 2) {
            auto& lut = (k == 0) ? reg.lut_a : reg.lut_b;
            lut.resize(static_cast<std::size_t>(cnt));
            for (std::int32_t j = 0; j < cnt; ++j) lut[static_cast<std::size_t>(j)] = r.u16();
        } else {
            r.skip(2ull * static_cast<std::size_t>(cnt));   // LUT C = rail overlay
        }
    }

    if (!r.ok || r.c != r.n) return std::nullopt;   // cursor-exact like the loader
    if (!reg.lut_a.empty()) reg.ruin_def_lo = reg.lut_a[0];
    return reg;
}

AppearanceRegistry AppearanceRegistry::derive_from_grid(const CityGrid& grid) {
    AppearanceRegistry reg;

    // The ruin banks are not in the grid's baked stacks, and the app
    // does not wire the exact registry yet, so the fallback carries the stock
    // locations.dat banks (one record each, sequential ids; pinned against
    // the file by rnd5_ruin_banks_match_locations_dat, read live
    // 1.2). A modded locations.dat would not be honoured on this path.
    const auto stock_bank = [](std::uint16_t first) {
        std::array<std::uint16_t, 16> rec{};
        for (std::size_t i = 0; i < rec.size(); ++i)
            rec[i] = static_cast<std::uint16_t>(first + i);
        return RuinBank{rec};
    };
    reg.bank_a = stock_bank(489);
    reg.bank_b = stock_bank(505);
    reg.bank_c = stock_bank(521);

    // Observed def-word pools (streets carry 542/546; buildings the LUT picks).
    std::vector<std::uint16_t> defs_lo, defs_hi;
    const auto add_unique = [](std::vector<std::uint16_t>& v, std::uint16_t x) {
        if (x == 0xFFFF) return;
        if (std::find(v.begin(), v.end(), x) == v.end()) v.push_back(x);
    };

    // Per-template middle/roof pools from the baked stacks.
    struct Pool {
        std::vector<std::uint16_t> middles, roofs;
    };
    std::vector<Pool> pools;
    std::uint16_t max_tpl = 0;
    const auto tpl_of = [](const Cell& c) -> std::uint16_t {
        if (c.word_0c != 0xFFFF) return c.word_0c;
        return c.levels.empty() ? 0xFFFF : c.levels[0];
    };
    for (const Cell& c : grid.cells()) {
        add_unique(defs_lo, c.def_tile_lo);
        add_unique(defs_hi, c.def_tile_hi);
        const std::uint16_t t = tpl_of(c);
        if (t == 0xFFFF) continue;
        if (t > max_tpl) max_tpl = t;
        if (c.levels.size() < 3) continue;   // 1/2-level cells carry no body pool
        if (t >= pools.size()) pools.resize(t + 1);
        Pool& p = pools[t];
        for (std::size_t i = 1; i + 1 < c.levels.size(); ++i)
            add_unique(p.middles, c.levels[i]);
        add_unique(p.roofs, c.levels[c.levels.size() - 1]);
    }
    std::sort(defs_lo.begin(), defs_lo.end());
    std::sort(defs_hi.begin(), defs_hi.end());
    // Prepend a pad entry so index 0 stays unreachable like the stock LUTs.
    if (!defs_lo.empty()) defs_lo.insert(defs_lo.begin(), defs_lo.front());
    if (!defs_hi.empty()) defs_hi.insert(defs_hi.begin(), defs_hi.front());
    reg.lut_a = std::move(defs_lo);
    reg.lut_b = std::move(defs_hi);

    // Templates: identity base (probe: base_tile == index 308/308); one
    // synthetic variant group per template that showed a multi-level body.
    reg.templates.resize(static_cast<std::size_t>(max_tpl) + 1);
    for (std::size_t t = 0; t < reg.templates.size(); ++t) {
        reg.templates[t].base = static_cast<std::uint16_t>(t);
        // A template names its variant group in one byte
        // (rec20), so the 256th group is the last one a template can carry.
        // The index used to be stored `& 0xFF` (the 257th body pointed at
        // group 0, another building's floors) behind a cap test that compared
        // a byte with a count above 255 and could not fire. Templates past
        // the 256th group carry no variant and keep their look.
        if (t < pools.size() && !pools[t].middles.empty() &&
            !pools[t].roofs.empty() && reg.groups.size() < 256) {
            AppearanceGroup g;
            g.tab0 = pools[t].middles;
            g.tab2 = pools[t].roofs;
            reg.templates[t].variants.push_back(
                static_cast<std::uint8_t>(reg.groups.size()));
            reg.groups.push_back(std::move(g));
        }
    }

    // type_starts[3] (business masters): modal (groundTemplate - biz_kind)
    // over the baked masters — stock data resolves to 95.
    std::vector<std::pair<int, int>> votes;   // (start, count)
    for (const Cell& c : grid.cells()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const std::uint16_t t = tpl_of(c);
        if (t == 0xFFFF) continue;
        const int start = static_cast<int>(t) - static_cast<int>(c.biz_kind);
        if (start < 0) continue;
        bool found = false;
        for (auto& v : votes)
            if (v.first == start) { ++v.second; found = true; break; }
        if (!found) votes.push_back({start, 1});
    }
    int best = -1, best_n = 0;
    for (const auto& v : votes)
        if (v.second > best_n) { best = v.first; best_n = v.second; }
    if (best >= 0) reg.type_starts[3] = best;
    return reg;
}

void set_under_works_mask(Cell& c, bool rebuild) {
    c.tile_skip_mask = 0;
    if (rebuild) {
        for (std::size_t i = 0; i < c.levels.size() && i < 8; ++i)
            c.tile_skip_mask |= static_cast<std::uint8_t>(1u << i);
    } else {
        c.tile_skip_mask = 1;
    }
}

bool regen_level_stack(Cell& c, int works_state, const AppearanceRegistry& reg,
                       IRng& rng) {
    c.tile_skip_mask = 0;                     // ALWAYS clear the mask
    if (works_state != 3) return false;       // states 0/1/2/4 keep the look
    if (!reg.valid() || c.levels.empty()) return false;

    const std::size_t n = c.levels.size();    // level count is REUSED
    c.level_lifts.resize(n, 0);

    // defLo/defHi re-roll (rand 0x16B/0x16C) — happens even for short stacks.
    c.def_tile_lo = pick_lut(reg.lut_a, rng, c.def_tile_lo);
    c.def_tile_hi = pick_lut(reg.lut_b, rng, c.def_tile_hi);

    const std::uint16_t tpl_idx =
        (c.word_0c != 0xFFFF && c.word_0c < reg.templates.size()) ? c.word_0c
                                                                  : c.levels[0];
    if (tpl_idx >= reg.templates.size()) return false;
    const AppearanceTemplate& T = reg.templates[tpl_idx];
    c.word_0c = tpl_idx;
    c.levels[0] = T.base;
    c.level_lifts[0] = 0;
    if (n < 3 || n > 5) return false;         // only 3..5-level stacks re-roll
    if (T.variants.empty()) return false;

    // One variant roll even when variantCount == 1 (consumes RNG — 0x16D).
    const std::uint8_t g_idx =
        T.variants[rng.next_u32() % T.variants.size()];
    if (g_idx >= reg.groups.size()) return false;
    const AppearanceGroup& G = reg.groups[g_idx];
    if (G.tab0.empty() || G.tab2.empty()) return false;

    // Middles INCLUDING the old attic slot roll from tab0 (rand 0x16E each);
    // the roof comes from the SAME group's tab2 (rand 0x16F) at even lift —
    // an original attic building loses its half-step when rebuilt.
    for (std::size_t i = 1; i <= n - 2; ++i) {
        c.levels[i] = pick_tab(G.tab0, rng, c.levels[i]);
        c.level_lifts[i] = static_cast<std::uint8_t>(2 * i);
    }
    c.levels[n - 1] = pick_tab(G.tab2, rng, c.levels[n - 1]);
    c.level_lifts[n - 1] = static_cast<std::uint8_t>(2 * n - 2);
    return true;
}

bool generate_level_stack(Cell& c, int structural_type, int kind, int middles,
                          int attic, const Cell* master,
                          const AppearanceRegistry& reg, IRng& rng) {
    if (!reg.valid()) return false;
    if (attic == 2) attic = static_cast<int>(rng.next_u32() & 1u);   // 0x16A coin
    if (structural_type < 0 ||
        structural_type >= static_cast<int>(reg.type_starts.size()))
        return false;
    const std::int64_t tpl64 = reg.type_starts[structural_type] + kind;
    if (tpl64 < 0 || tpl64 >= static_cast<std::int64_t>(reg.templates.size()))
        return false;
    const auto tpl_idx = static_cast<std::uint16_t>(tpl64);
    const AppearanceTemplate& T = reg.templates[tpl_idx];

    c.word_0c = tpl_idx;
    c.def_tile_lo = pick_lut(reg.lut_a, rng, c.def_tile_lo);   // 0x16B
    c.def_tile_hi = pick_lut(reg.lut_b, rng, c.def_tile_hi);   // 0x16C
    c.tile_skip_mask = 0;

    if (T.variants.empty()) {                 // 1-level cell
        c.levels.assign(1, T.base);
        c.level_lifts.assign(1, 0);
        return true;
    }
    const std::uint8_t g_idx =
        T.variants[rng.next_u32() % T.variants.size()];        // 0x16D
    if (g_idx >= reg.groups.size()) return false;
    const AppearanceGroup& G = reg.groups[g_idx];
    if (G.tab0.empty() || G.tab2.empty()) return false;

    const int a5 = middles < 0 ? 0 : middles;
    const auto set = [&](std::size_t i, std::uint16_t lv, std::uint8_t lift) {
        c.levels[i] = lv;
        c.level_lifts[i] = lift;
    };

    if (master && master->levels.size() >= static_cast<std::size_t>(a5) + 2) {
        // PART branch: copy the master's middles (and roof) so a footprint
        // reads as one structure.
        const auto& ml = master->levels;
        if (attic && !G.tab1.empty()) {
            const std::size_t n = static_cast<std::size_t>(a5) + 3;
            c.levels.assign(n, T.base);
            c.level_lifts.assign(n, 0);
            for (int i = 1; i <= a5; ++i)
                set(static_cast<std::size_t>(i), ml[static_cast<std::size_t>(i)],
                    static_cast<std::uint8_t>(2 * i));
            if (ml.size() == n) {
                set(n - 2, ml[n - 2], static_cast<std::uint8_t>(2 * n - 4));
                set(n - 1, ml[n - 1], static_cast<std::uint8_t>(2 * n - 3));
            } else {
                set(n - 2, pick_tab(G.tab1, rng, T.base),          // 0x176
                    static_cast<std::uint8_t>(2 * n - 4));
                set(n - 1, ml[ml.size() - 1],
                    static_cast<std::uint8_t>(2 * n - 3));
            }
        } else {
            const std::size_t n = static_cast<std::size_t>(a5) + 2;
            c.levels.assign(n, T.base);
            c.level_lifts.assign(n, 0);
            for (int i = 1; i <= a5; ++i)
                set(static_cast<std::size_t>(i), ml[static_cast<std::size_t>(i)],
                    static_cast<std::uint8_t>(2 * i));
            set(n - 1, ml[ml.size() - 1],
                static_cast<std::uint8_t>(2 * n - 2));   // master's roof
        }
        return true;
    }

    // FRESH roll.
    if (attic && !G.tab1.empty()) {
        // Attic build: n = a5+3; roof RE-ROLLS the variant group (0x172) and
        // seats at the odd half-step 2n-3 directly on the attic.
        const std::size_t n = static_cast<std::size_t>(a5) + 3;
        c.levels.assign(n, T.base);
        c.level_lifts.assign(n, 0);
        for (int i = 1; i <= a5; ++i)
            set(static_cast<std::size_t>(i), pick_tab(G.tab0, rng, T.base),   // 0x170
                static_cast<std::uint8_t>(2 * i));
        set(n - 2, pick_tab(G.tab1, rng, T.base),                             // 0x171
            static_cast<std::uint8_t>(2 * n - 4));
        const std::uint8_t g2_idx =
            T.variants[rng.next_u32() % T.variants.size()];                   // 0x172
        const AppearanceGroup& G2 =
            g2_idx < reg.groups.size() ? reg.groups[g2_idx] : G;
        set(n - 1, pick_tab(G2.tab2.empty() ? G.tab2 : G2.tab2, rng, T.base), // 0x173
            static_cast<std::uint8_t>(2 * n - 3));
    } else if (attic) {
        // Attic wanted, group has none: plain n = a5+2 (rand 0x174/0x175).
        const std::size_t n = static_cast<std::size_t>(a5) + 2;
        c.levels.assign(n, T.base);
        c.level_lifts.assign(n, 0);
        for (int i = 1; i <= a5; ++i)
            set(static_cast<std::size_t>(i), pick_tab(G.tab0, rng, T.base),
                static_cast<std::uint8_t>(2 * i));
        set(n - 1, pick_tab(G.tab2, rng, T.base),
            static_cast<std::uint8_t>(2 * n - 2));
    } else {
        // No attic (rand 0x16E per middle + 0x16F roof).
        const std::size_t n = static_cast<std::size_t>(a5) + 2;
        c.levels.assign(n, T.base);
        c.level_lifts.assign(n, 0);
        for (int i = 1; i <= a5; ++i)
            set(static_cast<std::size_t>(i), pick_tab(G.tab0, rng, T.base),
                static_cast<std::uint8_t>(2 * i));
        set(n - 1, pick_tab(G.tab2, rng, T.base),
            static_cast<std::uint8_t>(2 * n - 2));
    }
    return true;
}

}  // namespace goc::core
