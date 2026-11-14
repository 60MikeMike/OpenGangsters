// Graphics/Actions.xtx — the 13x51 (animSet x action) -> animId remap table
// (runtime copy at city+0x1E98, loader
// sub_48A6B0, mapper sub_48A750). Rows = animSet (0 standard, 1 rifle,
// 2 shotgun, 3 tommy, ... 12 on-fire); columns = action byte (0 walk, 1 run,
// 2 stand, 3 flee, 13 death, ...). 0xFFFF = unset; the mapper falls back to
// the first non-0xFFFF row in the same column, else 0.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace goc::data {

class ActionsTable {
public:
    static constexpr int kRows = 13;   // anim sets
    static constexpr int kCols = 51;   // actions

    static std::optional<ActionsTable> parse(const std::string& text);
    static std::optional<ActionsTable> load(const std::string& path);  // XTX decode

    // sub_48A750: table[set][action], 0xFFFF -> column scan, none -> 0. u8 result.
    std::uint8_t anim_for(int anim_set, int action) const;
    std::uint16_t raw(int anim_set, int action) const {
        if (anim_set < 0 || anim_set >= kRows || action < 0 || action >= kCols)
            return 0xFFFF;
        return t_[static_cast<std::size_t>(anim_set * kCols + action)];
    }

private:
    std::vector<std::uint16_t> t_;  // 13*51, row-major
};

// Action byte values used by the movement/AI layer (spec §8.1 column list).
enum class PersonAction : std::uint8_t {
    Walk = 0, Run = 1, Stand = 2, Flee = 3, Death = 13,
};

}  // namespace goc::data
