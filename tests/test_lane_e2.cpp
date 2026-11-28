// (wave 45): SITE-GATE-FLAG-WINDOW.
//
// 0x609CF0 (thunk 0x408C33) fails a cell whose GetType (vt+0x20) is outside 1..10, whose flag
// word (vt+0x88 = 0x5275A0, `(this[14] >> 3) & 0x7FF`) has 0x80 or 0x400 set (`test ax, 480h`
// @0x609D47) or whose works state (vt+0xC8 = 0x5268B0, `this[14] & 7`) is non-zero (@0x609D55),
// before its rand(0x13) % 4 door scan. At a block centre it takes a type-2 office's link words
// (+0x56 / +0x58) and runs the same four tests on the link cell (@0x609DAE-@0x609DE0). A part
// (class 0x781260) answers all three off its master (0x6B79A0 / 0x6B7660 / 0x6B7940).

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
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

bool e2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool e2_load_scene1(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

bool e2_is_part(const Cell& c) {
    return c.cls == CellClass::BusinessB && (c.master_col != 0xFFFF || c.master_row != 0xFFFF);
}

bool e2_clean(const Cell& m) {
    return m.type >= 1 && m.type <= 10 && (m.order_flags & 0x480u) == 0 && m.works_state == 0;
}

// A stream that counts its draws (always 0).
class E2CountRng final : public goc::core::IRng {
public:
    std::uint32_t next_u32() override {
        ++draws;
        return 0;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;
};

// site_gate with a counting stream: {result, draws}.
std::pair<bool, int> e2_gate(const World& w, int fc, int fr) {
    E2CountRng rng;
    const bool ok = w.civilians().site_gate(fc, fr, w.movement(), &rng);
    return {ok, rng.draws};
}

}  // namespace

// The front gate: a Scene1 shop part with a door (not a block centre) whose master is clean
// passes with one draw. Its master's flag word with 0x80 (the booked Shut Down / raze) or
// 0x400, or a works state (a fire's 2, a build's 4), fails it with no draw; 0x100 / 0x40 (not
// in the window) leave it passing. The part's own bytes are not read (the master answers).
// Red before: every staged window passed with one draw.
GOC_TEST(e2_site_gate_refuses_the_flag_window_and_works_on_the_cell) {
    if (!e2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(e2_load_scene1(w));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    Cell* part = nullptr;
    for (const Cell& cc : grid.cells()) {
        if (!e2_is_part(cc) || (cc.fine_col % 5 == 2 && cc.fine_row % 5 == 2)) continue;
        const Cell* m = grid.at(cc.master_col, cc.master_row);
        if (!m || m->type != 3 || !e2_clean(*m)) continue;
        if (!w.debug_site_has_door(cc.fine_col, cc.fine_row)) continue;
        part = grid.at_mutable(cc.fine_col, cc.fine_row);
        break;
    }
    EXPECT(part != nullptr);
    if (!part) return;
    Cell* master = grid.at_mutable(part->master_col, part->master_row);
    EXPECT(master != nullptr);
    if (!master) return;
    const int fc = part->fine_col, fr = part->fine_row;
    std::printf("  part (%d,%d) of master (%u,%u), master flags 0x%X works %d\n", fc, fr,
                master->fine_col, master->fine_row, master->order_flags, master->works_state);
    const std::uint16_t flags0 = master->order_flags;
    auto r = e2_gate(w, fc, fr);
    EXPECT(r.first);
    EXPECT_EQ(r.second, 1);

    master->order_flags = static_cast<std::uint16_t>(flags0 | 0x80u);
    r = e2_gate(w, fc, fr);
    EXPECT(!r.first);
    EXPECT_EQ(r.second, 0);
    EXPECT(!w.debug_site_has_door(fc, fr));

    master->order_flags = static_cast<std::uint16_t>(flags0 | 0x400u);
    r = e2_gate(w, fc, fr);
    EXPECT(!r.first);
    EXPECT_EQ(r.second, 0);

    master->order_flags = static_cast<std::uint16_t>(flags0 | 0x140u);
    r = e2_gate(w, fc, fr);
    EXPECT(r.first);
    EXPECT_EQ(r.second, 1);
    master->order_flags = flags0;

    master->works_state = 2;
    r = e2_gate(w, fc, fr);
    EXPECT(!r.first);
    EXPECT_EQ(r.second, 0);
    master->works_state = 4;
    r = e2_gate(w, fc, fr);
    EXPECT(!r.first);
    EXPECT_EQ(r.second, 0);
    master->works_state = 0;

    // The part's own bytes: vt+0x88 / vt+0xC8 forward to the master (0x6B7660 / 0x6B7940).
    part->order_flags = static_cast<std::uint16_t>(part->order_flags | 0x80u);
    part->works_state = 2;
    r = e2_gate(w, fc, fr);
    EXPECT(r.first);
    EXPECT_EQ(r.second, 1);
}

// The block-centre arm: a Scene1 office (type 2 at x % 5 == 2, y % 5 == 2) that passes takes
// its link cell (+0x56 / +0x58), which takes the four tests again. The link cell's answering
// cell (its master for a part) under works or with 0x80 / 0x400 fails the office with no
// draw; the office's own 0x80 fails it at the front gate. Red before: all three passed with
// one draw.
GOC_TEST(e2_site_gate_refuses_an_office_whose_link_cell_is_in_the_window) {
    if (!e2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(e2_load_scene1(w));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    Cell* office = nullptr;
    Cell* link = nullptr;
    for (const Cell& cc : grid.cells()) {
        if (cc.fine_col % 5 != 2 || cc.fine_row % 5 != 2) continue;
        if (cc.type != 2 || !cc.premises || cc.premises->tile_col == 0xFFFF) continue;
        if (!e2_clean(cc)) continue;
        Cell* l = grid.at_mutable(cc.premises->tile_col, cc.premises->tile_row);
        if (!l) continue;
        Cell* lt = e2_is_part(*l) ? grid.at_mutable(l->master_col, l->master_row) : l;
        if (!lt || !e2_clean(*lt) || lt == &cc) continue;
        if (!w.debug_site_has_door(cc.fine_col, cc.fine_row)) continue;
        office = grid.at_mutable(cc.fine_col, cc.fine_row);
        link = lt;
        break;
    }
    EXPECT(office != nullptr);
    if (!office || !link) return;
    const int fc = office->fine_col, fr = office->fine_row;
    std::printf("  office (%d,%d), link (%u,%u) answering cell (%u,%u) type %d\n", fc, fr,
                office->premises->tile_col, office->premises->tile_row, link->fine_col,
                link->fine_row, link->type);
    auto r = e2_gate(w, fc, fr);
    EXPECT(r.first);
    EXPECT_EQ(r.second, 1);

    link->works_state = 1;
    r = e2_gate(w, fc, fr);
    EXPECT(!r.first);
    EXPECT_EQ(r.second, 0);
    link->works_state = 0;

    const std::uint16_t lf = link->order_flags;
    link->order_flags = static_cast<std::uint16_t>(lf | 0x80u);
    r = e2_gate(w, fc, fr);
    EXPECT(!r.first);
    EXPECT_EQ(r.second, 0);
    link->order_flags = static_cast<std::uint16_t>(lf | 0x400u);
    r = e2_gate(w, fc, fr);
    EXPECT(!r.first);
    EXPECT_EQ(r.second, 0);
    link->order_flags = lf;

    const std::uint16_t of = office->order_flags;
    office->order_flags = static_cast<std::uint16_t>(of | 0x80u);
    r = e2_gate(w, fc, fr);
    EXPECT(!r.first);
    EXPECT_EQ(r.second, 0);
    office->order_flags = of;

    r = e2_gate(w, fc, fr);
    EXPECT(r.first);
    EXPECT_EQ(r.second, 1);
}
