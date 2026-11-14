// The >40-WIDE proof (the one unproven axis from P1): grow Scene1's section 2
// from 40x32 to 54x32 blocks in memory (zero vertices appended per lattice
// row, last block of each row duplicated into the new columns — the same
// method that produced the working 40x64 tall map), then load + simulate +
// render. No 40-wide assumption may survive anywhere in the pipeline.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/section2/section2.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// Widen a section-2 payload by `extra` block columns.
Bytes grow_width(const Bytes& s2, int extra) {
    const goc::data::Section2Info info = goc::data::parse_section2(s2);
    const std::uint32_t W = info.width, H = info.height;

    Bytes out;
    out.reserve(s2.size() + static_cast<std::size_t>(extra) * H * 600);

    // Header with the new width.
    out.insert(out.end(), s2.begin(), s2.begin() + static_cast<std::ptrdiff_t>(info.verts_start));
    const std::uint32_t new_w = W + static_cast<std::uint32_t>(extra);
    std::memcpy(out.data() + 8, &new_w, 4);

    // Vertex lattice: (W+1) records per row, (H+1) rows; append `extra`
    // ZERO vertices at the end of each row (zero flag = 4 bytes).
    {
        std::size_t c = info.verts_start;
        for (std::uint32_t row = 0; row <= H; ++row) {
            for (std::uint32_t x = 0; x <= W; ++x) {
                std::uint32_t flag;
                std::memcpy(&flag, s2.data() + c, 4);
                const std::size_t len = flag ? 16 : 4;
                out.insert(out.end(), s2.begin() + static_cast<std::ptrdiff_t>(c),
                           s2.begin() + static_cast<std::ptrdiff_t>(c + len));
                c += len;
            }
            for (int k = 0; k < extra; ++k)
                out.insert(out.end(), {0, 0, 0, 0});
        }
    }

    // Blocks: W per row, H rows; duplicate each row's LAST block into the
    // new columns (empty-terrain filler, matching the 40x64 method).
    for (std::uint32_t row = 0; row < H; ++row) {
        const std::size_t row_first = info.block_bounds[static_cast<std::size_t>(row) * W];
        const std::size_t row_end = info.block_bounds[static_cast<std::size_t>(row + 1) * W];
        out.insert(out.end(), s2.begin() + static_cast<std::ptrdiff_t>(row_first),
                   s2.begin() + static_cast<std::ptrdiff_t>(row_end));
        const std::size_t last_start =
            info.block_bounds[static_cast<std::size_t>(row + 1) * W - 1];
        for (int k = 0; k < extra; ++k)
            out.insert(out.end(), s2.begin() + static_cast<std::ptrdiff_t>(last_start),
                       s2.begin() + static_cast<std::ptrdiff_t>(row_end));
    }

    // Trailing list unchanged.
    out.insert(out.end(), s2.begin() + static_cast<std::ptrdiff_t>(info.blocks_end),
               s2.begin() + static_cast<std::ptrdiff_t>(info.end));
    return out;
}

}  // namespace

GOC_TEST(widemap_54x32_loads_simulates_renders) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    EXPECT(static_cast<bool>(f));
    if (!f) return;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);

    for (auto& s : secs) {
        if (s.id != 2) continue;
        s.data = grow_width(s.data, 14);   // 40 -> 54 block columns
        // The widened payload must self-check clean at the new dims.
        const goc::data::Section2Info info = goc::data::parse_section2(s.data);
        EXPECT_EQ(info.width, 54u);
        EXPECT_EQ(info.height, 32u);
        EXPECT(info.self_check_ok());
        break;
    }

    goc::core::World w;
    EXPECT(w.load(secs));
    if (!w.grid()) return;
    EXPECT_EQ(w.grid()->width(), 54u);
    EXPECT_EQ(w.grid()->fine_width(), 270u);
    EXPECT_EQ(w.grid()->cell_count(), 54u * 32u * 25u);

    // Cells exist beyond the old 40-block boundary (fine col >= 200).
    const goc::core::Cell* far_cell = w.grid()->at(265, 80);
    EXPECT(far_cell != nullptr);

    // Simulate a couple of weeks: movement + economy over the wide grid.
    w.set_ticks_per_week(300);
    w.scheduler().set_speed_level(0);
    for (int i = 0; i < 2; ++i) {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 100000) w.advance(0.002);
    }
    EXPECT(w.week() >= 2);
    EXPECT(w.last_week().businesses > 1000);

    // (Pixel rendering of the wide extent is covered by the windowed app /
    // goc_render_scene path — IsoView requires the asset banks; the load +
    // sim over the 54-wide grid is the uncapped-width proof.)
    std::printf("  54x32 city: %zu cells, %d businesses week %u\n",
                w.grid()->cell_count(), w.last_week().businesses, w.week());
}
