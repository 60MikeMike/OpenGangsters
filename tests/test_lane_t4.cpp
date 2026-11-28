// (wave 44): RING-PART-TYPE-FORWARD.
//
// 0x609F40 (the Buy exec's phase-1 site test and the AI planners' site probe), its Lot ring's
// door test 0x60DB50 and its centre ring's held-cell gate 0x609CF0 read the cell's GetType
// (vt+0x20), and 0x609F40 its vacant flag (vt+0xDC). A part (class 0x781260, a type-3 / 9
// cell linked to its master) forwards both to its master +0x6C (0x6B79A0 / 0x6B7990); every
// other class answers for itself (0x61F7C0 `this[7]`, 0x527520 `+0x28 bit 4`). The template
// (vt+0x1C = 0x61F7B0, `this + 12`) is the cell's own in every class, so a part's door table
// stays its own.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/move/civilian_director.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CellClass;
using goc::core::CityGrid;
using goc::core::World;

namespace {

bool t4_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool t4_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

int t4_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

bool t4_is_part(const Cell& c) {
    return c.cls == CellClass::BusinessB && (c.master_col != 0xFFFF || c.master_row != 0xFFFF);
}

// 0x609F40's front gate on the master (a part forwards the flag word and the works state).
bool t4_clean(const Cell& m) {
    return m.type >= 1 && m.type <= 10 && (m.order_flags & 0x480u) == 0 && m.works_state == 0;
}

// A stream that counts its draws (always 0).
class T4CountRng final : public goc::core::IRng {
public:
    std::uint32_t next_u32() override {
        ++draws;
        return 0;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;
};

// The block ring of (fc, fr), block-slot order (column-major; the centre skipped).
std::vector<Cell*> t4_ring(CityGrid& grid, int fc, int fr) {
    std::vector<Cell*> out;
    const int bx = fc / 5, by = fr / 5;
    for (int col = 1; col < 4; ++col)
        for (int row = 1; row < 4; ++row) {
            if (col == 2 && row == 2) continue;
            Cell* c = grid.at_mutable(static_cast<std::uint32_t>(bx * 5 + col),
                                      static_cast<std::uint32_t>(by * 5 + row));
            if (c) out.push_back(c);
        }
    return out;
}

}  // namespace

// The front gate (GetType 1..10), the Lot ring's door test 0x60DB50 and the centre ring's
// gate 0x609CF0 read a part's type off its master (0x6B79A0). A Scene1 shop part with a door,
// its own type byte staged to 0 (a byte vt+0x20 never returns for a part): all three pass on
// the master's type 3, and 0x609F40 draws its door scan's rand(0x13) % 4. Red before: the
// part's own byte failed all three, with no draw.
GOC_TEST(t4_site_gate_reads_a_parts_type_off_its_master) {
    if (!t4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(t4_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    const int g = t4_human(w);
    Cell* part = nullptr;
    for (const Cell& cc : grid.cells()) {
        if (!t4_is_part(cc) || (cc.fine_col % 5 == 2 && cc.fine_row % 5 == 2)) continue;
        const Cell* m = grid.at(cc.master_col, cc.master_row);
        if (!m || m->type != 3 || !t4_clean(*m)) continue;
        if (!civ.own_door(cc.fine_col, cc.fine_row, w.movement())) continue;
        part = grid.at_mutable(cc.fine_col, cc.fine_row);
        break;
    }
    EXPECT(part != nullptr);
    if (!part) return;
    std::printf("  part (%u,%u) of master (%u,%u), own type %d\n", part->fine_col,
                part->fine_row, part->master_col, part->master_row, part->type);
    EXPECT_EQ(part->type, 3);
    part->type = 0;
    EXPECT(civ.own_door(part->fine_col, part->fine_row, w.movement()));
    EXPECT(w.debug_site_has_door(part->fine_col, part->fine_row));
    T4CountRng rng;
    EXPECT(civ.buy_site_gate(part->fine_col, part->fine_row, g, w.movement(), rng));
    EXPECT_EQ(rng.draws, 1);
}

// 0x609F40's Lot arm is taken on GetType == 1 && vt+0xDC (vacant) && !0x60DB50; a part reads
// both off its master (0x6B79A0 / 0x6B7990). A doorless Scene1 shop part (own bytes: type 3,
// not vacant), its master staged as a Lot: not vacant, no Lot arm (the part's own door scan,
// one draw, fails); vacant, the Lot arm scans the ring: no held cell, it fails with no draw;
// the gang protects a ring building with a door, it passes (one draw, that cell's door).
// Red before: the part's own type 3 never took the Lot arm (false, one draw, each time).
GOC_TEST(t4_lot_arm_reads_a_parts_type_and_vacancy_off_its_master) {
    if (!t4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(t4_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    const int g = t4_human(w);
    Cell* part = nullptr;
    Cell* master = nullptr;
    Cell* held = nullptr;   // the master of a ring cell with a door, outside the part's building
    for (const Cell& cc : grid.cells()) {
        if (!t4_is_part(cc) || (cc.fine_col % 5 == 2 && cc.fine_row % 5 == 2)) continue;
        if (cc.vacant) continue;
        Cell* m = grid.at_mutable(cc.master_col, cc.master_row);
        if (!m || m->type != 3 || !t4_clean(*m) || m->vacant) continue;
        if (civ.own_door(cc.fine_col, cc.fine_row, w.movement())) continue;
        bool any_held = false;
        Cell* h = nullptr;
        for (Cell* r : t4_ring(grid, cc.fine_col, cc.fine_row)) {
            Cell* rm = t4_is_part(*r) ? grid.at_mutable(r->master_col, r->master_row) : r;
            if (!rm) continue;
            if (rm->runner_gang == g || rm->racket_gang == g) any_held = true;
            if (h || rm == m || r == m) continue;
            if (rm->runner_gang >= 0 || rm->racket_gang >= 0) continue;
            if (rm->kind_code < 1 || rm->kind_code > 10) continue;
            if (civ.own_door(r->fine_col, r->fine_row, w.movement())) h = rm;
        }
        if (any_held || !h) continue;
        part = grid.at_mutable(cc.fine_col, cc.fine_row);
        master = m;
        held = h;
        break;
    }
    EXPECT(part && master && held);
    if (!part || !master || !held) return;
    std::printf("  part (%u,%u) of master (%u,%u); ring building (%u,%u)\n", part->fine_col,
                part->fine_row, master->fine_col, master->fine_row, held->fine_col,
                held->fine_row);
    master->type = 1;   // staged: the master as a Lot (the part's own bytes untouched)
    master->vacant = false;
    {
        T4CountRng rng;
        EXPECT(!civ.buy_site_gate(part->fine_col, part->fine_row, g, w.movement(), rng));
        EXPECT_EQ(rng.draws, 1);
    }
    master->vacant = true;
    {
        T4CountRng rng;
        EXPECT(!civ.buy_site_gate(part->fine_col, part->fine_row, g, w.movement(), rng));
        EXPECT_EQ(rng.draws, 0);
    }
    held->racket_gang = static_cast<std::int8_t>(g);
    {
        T4CountRng rng;
        EXPECT(civ.buy_site_gate(part->fine_col, part->fine_row, g, w.movement(), rng));
        EXPECT_EQ(rng.draws, 1);
    }
}
