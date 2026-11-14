// Section-2 (city map) parser: block grid + 5x5 sub-cells + vertex array.
//
// Faithful port of, whose byte layouts come
// from the scenario loader dispatch sub_54EE90. The parser walks:
//   header(324) + (W+1)*(H+1) vertices + W*H blocks + trailing entity list,
// and its cursor must land exactly on the section length (self-check).
// The recode keeps the 5x5 sub-cell model but W and H are unbounded (no 40x32
// cap): the grid is sized from the parsed dims.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <vector>

namespace goc::data {

// Thrown when a sub-cell type is not loadable (11, >=14) — usually a parse desync.
struct Section2Unhandled : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Section2Info {
    std::uint32_t width = 0;   // block columns (u32 at +0x08)
    std::uint32_t height = 0;  // block rows    (u32 at +0x0C)
    std::size_t verts_start = 0;
    std::size_t blocks_start = 0;
    std::size_t blocks_end = 0;
    std::size_t end = 0;        // cursor after the trailing list
    std::size_t section_len = 0;
    std::vector<std::uint8_t> cell_types;  // one entry per sub-cell walked (optional census)
    // Byte cursor at the start of each block record (W*H+1 entries, the last
    // == blocks_end) — authoring support (width/height growth carves rows).
    std::vector<std::size_t> block_bounds;

    bool self_check_ok() const { return end == section_len; }
    std::uint32_t vertex_count() const { return (width + 1) * (height + 1); }
};

// Parse section-2 bytes. If nvert==0, derives (W+1)*(H+1). `collect_types`
// records every sub-cell's type byte into cell_types (for a census/validation).
// Throws Section2Unhandled on an unloadable type (parse desync indicator).
Section2Info parse_section2(const std::vector<std::uint8_t>& data,
                            std::uint32_t nvert = 0,
                            bool collect_types = false);

}  // namespace goc::data
