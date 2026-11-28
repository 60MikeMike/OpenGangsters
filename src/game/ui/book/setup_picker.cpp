#include "game/ui/book/setup_picker.h"

#include <algorithm>

#include "core/economy/economy.h"
#include "core/sim/business_rows.h"
#include "core/sim/world.h"
#include "data/scenario/econ_state.h"
#include "data/xtx/xtx_tables.h"

namespace goc::game::ui::book {

namespace {

std::string legal_name(const data::EconomicsTable* names, int k) {
    if (names && k >= 0 && static_cast<std::size_t>(k) < names->size())
        return (*names)[static_cast<std::size_t>(k)].name;
    return "Business " + std::to_string(k);
}

}  // namespace

std::array<std::vector<SetupRow>, kSetupCats> setup_lists(const data::EconState& st,
                                                          const data::EconomicsTable* names,
                                                          int size_cap, bool illegal) {
    std::array<std::vector<SetupRow>, kSetupCats> out;
    const int nrec = static_cast<int>(st.records.size());
    const auto size_of = [&](int k) {
        return k >= 0 && k < nrec ? st.records[static_cast<std::size_t>(k)].size : 0;
    };
    const auto add = [&](int list, int rec, int kind, int mode) {
        if (rec < 0 || rec >= nrec || size_of(rec) > size_cap) return;
        out[static_cast<std::size_t>(list)].push_back(
            {legal_name(names, rec), kind, mode, size_of(rec)});
    };
    // The EconState groups are in their logical order (0 Commercial, 1
    // Industrial, 4 Warehouse, 5 Charity, 7 Interactive residential); the
    // retail manager's storage order swaps 3 / 4,
    // which is why 0x541510 reads the Warehouse start at manager +0x30.
    // List 0 (0x541510 L57-L77): the record index from 0, Commercial's count.
    for (int i = 0; i < st.group_counts[0]; ++i) add(0, i, i, 3);
    // List 1 (L78-L101): Industrial less 124 and 139, by absolute index.
    const int s1 = st.group_starts[1];
    for (int i = 0; i < st.group_counts[1]; ++i)
        if (s1 + i != 124 && s1 + i != 139) add(1, s1 + i, s1 + i, 3);
    // L102-L115: the Warehouse group's first record, mode 6, kind 0.
    add(1, st.group_starts[4], 0, 6);
    // List 2 (L116-L136): Interactive residential, mode 9, kind = the index in
    // the group.
    for (int i = 0; i < st.group_counts[7]; ++i) add(2, st.group_starts[7] + i, i, 9);
    // List 3 (L137-L155): the Charity group's first record, mode 7, kind 0.
    add(3, st.group_starts[5], 0, 7);
    // List 4 (L156-L172): with +12620 set, the 15 illegal types, mode 2, size
    // byte 1 (no cap test).
    if (illegal)
        for (int t = 0; t < 15; ++t) out[4].push_back({core::illegal_row_name(t), t, 2, 1});
    return out;
}

bool setup_open(SetupPicker& p, const data::EconState& st, const data::EconomicsTable* names,
                const StripCoverCache& phase) {
    setup_close(p);
    p.lists = setup_lists(st, names, phase.cover.size_cap, phase.cover.illegal);
    p.sites = phase.sites;
    // 0x5419A0: every tab 0, an empty list's 2.
    for (int i = 0; i < kSetupCats; ++i)
        p.cat_state[static_cast<std::size_t>(i)] =
            p.lists[static_cast<std::size_t>(i)].empty() ? 2 : 0;
    // 0x5419F0 from -1: the first tab at 0 becomes the current one, lit.
    for (int i = 0; i < kSetupCats && p.cat < 0; ++i)
        if (p.cat_state[static_cast<std::size_t>(i)] == 0) {
            p.cat = i;
            p.cat_state[static_cast<std::size_t>(i)] = 1;
        }
    if (p.cat < 0) {
        setup_close(p);   // 0x5B1D70 L182-L185: 0x5424B0(0)
        return false;
    }
    p.open = true;   // 0x5424B0(1)
    return true;
}

void setup_close(SetupPicker& p) { p = SetupPicker{}; }

void setup_tab(SetupPicker& p, int i) {
    if (!p.open || i < 0 || i >= kSetupCats || i == p.cat ||
        p.cat_state[static_cast<std::size_t>(i)] == 2)
        return;
    // 0x5423C0 L28-L34: the old tab's state 0, the new one current; 0x5419F0
    // lights it, takes its list and zeroes the view's top +13436 and the
    // selection +13440 (L14-L15); 0x541FA0 rebuilds the rows. The selection
    // flag +13452 stays, so after an earlier pick row 0 of the new list is
    // the highlighted one, and 0x5B82F0's per-frame 0x541F70 re-reads it as
    // the staged type.
    if (p.cat >= 0) p.cat_state[static_cast<std::size_t>(p.cat)] = 0;
    p.cat = i;
    p.cat_state[static_cast<std::size_t>(i)] = 1;
    p.scroll = 0;
    if (p.sel >= 0) {
        p.sel = -1;
        setup_pick_row(p, 0);
    }
}

void setup_page(SetupPicker& p, int dir) {
    if (!p.open) return;
    const int n = static_cast<int>(p.rows().size());
    if (dir < 0)
        p.scroll = std::max(0, p.scroll - kSetupRows);
    else if (p.scroll + kSetupRows < n)
        p.scroll = std::max(0, std::min(p.scroll + kSetupRows, n - kSetupRows));
}

bool setup_pick_row(SetupPicker& p, int i) {
    if (!p.open || i < 0 || i >= kSetupRows) return false;
    const int idx = p.scroll + i;
    const std::vector<SetupRow>& rows = p.rows();
    if (idx >= static_cast<int>(rows.size())) return false;
    p.sel = idx;
    const SetupRow& r = rows[static_cast<std::size_t>(idx)];
    p.kind = r.kind;   // 0x541F70: +12624 = entry +4
    p.mode = r.mode;   //           +12628 = entry +8
    p.size = r.size;
    p.name = r.name;   // 0x5B82F0 L68-L70: 0x541D20(kind, mode)'s name
    return true;
}

bool setup_restore(SetupPicker& p, int mode, int kind) {
    if (!p.open) return false;
    for (int c = 0; c < kSetupCats; ++c) {
        const auto& rows = p.lists[static_cast<std::size_t>(c)];
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].mode == mode && rows[i].kind == kind) {
                if (p.cat >= 0) p.cat_state[static_cast<std::size_t>(p.cat)] = 0;
                p.cat = c;
                p.cat_state[static_cast<std::size_t>(c)] = 1;
                p.scroll = static_cast<int>(i) / kSetupRows * kSetupRows;
                return setup_pick_row(p, static_cast<int>(i) - p.scroll);
            }
    }
    return false;
}

bool setup_site_ok(const core::World& w, const SetupPicker& p, int fc, int fr, int human) {
    if (p.kind < 0 || p.mode == 0 || human < 0 || !w.grid()) return false;
    const SiteMask* m = setup_row_mask(p.sites, p.mode, p.size);
    if (!m || !m->test(fc, fr)) return false;
    if (p.mode != 2) return true;
    const data::EconState* st = w.econ_state();
    if (!st || p.kind >= static_cast<int>(st->illegal_records.size())) return false;
    const core::Cell* c =
        w.grid()->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    const auto& rec = st->illegal_records[static_cast<std::size_t>(p.kind)];
    return c && c->land_value >= rec.lv_min && c->land_value <= rec.lv_max;
}

std::int32_t setup_quote(const core::World& w, const SetupPicker& p, int fc, int fr) {
    if (p.kind < 0 || !w.grid() || !w.economy()) return 0;
    const core::Cell* c = w.grid()->at(static_cast<std::uint32_t>(fc),
                                       static_cast<std::uint32_t>(fr));
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = w.grid()->at(c->master_col, c->master_row);
    if (!c) return 0;
    const int q = w.economy()->quote_order_money(p.mode, p.kind, c->land_value);
    return q > 0 ? q : 0;
}

SetupHover setup_hover(const core::World& w, const SetupPicker& p, int human, int map_x,
                       int map_y) {
    SetupHover h;
    // 0x756790: integer division as idiv (truncating), the row's +3.
    const int col = map_x / 20, row = (map_y + 3) / 20;
    const int cx = 20 * col, cy = 20 * row;
    const int bc = col % 5, br = row % 5;   // v17 / v6
    // (.3): 0x401CC1 (0x411D30) tests the Rooftop child's +0x1F8
    // bitmap, which 0x5B78F0 (0x542540 -> thunk 0x404232; message flags 3, [2] =
    // panel +0x2E08) points at the panel's +0x2E08. 0x542540 has just copied the
    // staged row's mask there: 0x5AAE30 (ecx = +0x2DAC, `add ecx, 5Ch`) per size, then
    // +0x10C for a mode-2 row. So the hover is the row's mask alone: no land-value
    // test (the card's setup_site_ok CHOICE) and no human gate.
    (void)w;
    (void)human;
    const SiteMask* mask = p.kind >= 0 ? setup_row_mask(p.sites, p.mode, p.size) : nullptr;
    const auto ok = [&] { return mask && mask->test(col, row); };
    switch (p.size) {   // +444
        case 1:
            if (!ok()) return h;
            h = {true, cx, cy, cx + 20, cy + 20, false};
            break;
        case 3:
            if (bc == 2 && (br == 1 || br == 3) && ok()) {
                h = {true, cx - 20, cy, cx + 40, cy + 20, false};
            } else if (((bc == 1 && br == 2) || (bc == 3 && br == 2)) && ok()) {
                h = {true, cx, cy - 20, cx + 20, cy + 40, false};
            }
            break;
        case 8:
        case 9: {
            if (!ok()) return h;
            const int x0 = 100 * (col / 5) + 20, y0 = 100 * (row / 5) + 20;
            h = {true, x0, y0, x0 + 60, y0 + 60, p.size == 8};
            break;
        }
        default:
            break;
    }
    return h;
}

}  // namespace goc::game::ui::book
