#include "core/sim/keeper_attitudes.h"

namespace goc::core {

namespace {

// 0x5A2B10 (hostility, vt+0x6C of class 15) / 0x5A2BB0 (fear): byte + the int16 delta,
// below 0 -> 0, above 255 -> 255.
void add_saturating(std::uint8_t& b, int d) {
    const int x = static_cast<int>(b) + d;
    b = static_cast<std::uint8_t>(x < 0 ? 0 : (x > 255 ? 255 : x));
}

// 0x5C4610 hands a cell back its own +4 / +5: a type-3/9 part answers its master's (vt+0x11C
// = 0x6B7A20 on the 0x781260 part; 0 on the 0x780AC0 master, 0x626DB0). The recode keeps
// the master on every part (Cell::master_col / master_row) and none on a master.
bool is_own_master(const Cell& c) {
    return c.master_col == 0xFFFF && c.master_row == 0xFFFF;
}

}  // namespace

bool keeper_is_class15(const Cell& m) {
    int g = m.runner_gang;
    if (g < 0 && m.premises && m.premises->ill_type <= 14) g = m.premises->owner_gang;
    return g < 0 && m.occupied != 0;
}

void priest_opinion_spread(const Entity& priest, CityGrid& grid) {
    const int ax = priest.anchor_col;   // movsx word [esi+70h]
    const int ay = priest.anchor_row;   // movsx word [esi+72h]
    const int w = static_cast<int>(grid.fine_width());
    const int h = static_cast<int>(grid.fine_height());
    for (int dx = -50; dx <= 50; ++dx) {
        const int x = ax + dx;
        for (int dy = -50; dy <= 50; ++dy) {
            const int y = ay + dy;
            if (x < 0 || y < 0 || x >= w || y >= h) continue;   // 0x664D50: none
            Cell* c = grid.at_mutable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!c) continue;
            const auto type = static_cast<std::int8_t>(c->type);   // vt+0x20, signed
            if (type <= 0 || type >= 11) continue;
            if (!is_own_master(*c) || !keeper_is_class15(*c)) continue;
            for (std::size_t g = 0; g < 4; ++g) {
                const int d = (static_cast<int>(priest.attitude_hostility[g]) -
                               static_cast<int>(c->occ_hostility[g])) / 10;
                add_saturating(c->occ_hostility[g], d);
            }
        }
    }
}

void keeper_fear_decay(CityGrid& grid) {
    for (Cell& c : grid.cells_mutable()) {
        if (!is_own_master(c) || !keeper_is_class15(c)) continue;
        if (c.racket_gang < 0 || c.racket_gang > 3) continue;   // vt+0xB0: no owner
        if ((c.order_flags & 1) != 0 || (c.order_flags & 8) != 0) continue;
        add_saturating(c.occ_fear[static_cast<std::size_t>(c.racket_gang)], -5);
    }
}

void keeper_racket_tier_drift(CityGrid& grid) {
    for (Cell& c : grid.cells_mutable()) {
        if (!is_own_master(c) || !keeper_is_class15(c)) continue;
        if (c.racket_gang < 0 || c.racket_gang > 3) continue;   // vt+0xB0: no owner
        int d = 0;
        switch (c.racket_level) {   // the 0x6272B0 switch on block +0x79 + owner
            case 0: d = -16; break;
            case 1: d = -8; break;
            case 3: d = 2; break;
            case 4: d = 10; break;
            default: continue;      // 2 (Normal) and anything else: no case
        }
        add_saturating(c.occ_hostility[static_cast<std::size_t>(c.racket_gang)], d);
    }
}

}  // namespace goc::core
