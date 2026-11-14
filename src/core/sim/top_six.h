// The weekly top-6 most-wanted table (city+0x1E4; the 0x5C4C20
// rebuild + the 0x5C52E0 ranker). See top_six.cpp for the retail walk.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"

namespace goc::core {

struct TopSix {
    std::array<std::uint32_t, 6> slot{};   // entity index1, highest first
    std::uint32_t count = 0;               // city+0x2EE4
};

// One gang command's named submissions (city[127+g]: +0x488 / +0x48C / the
// command); index1 each, 0 = none.
struct GangSpecials {
    bool present = false;
    std::uint32_t accountant1 = 0;
    std::uint32_t lawyer1 = 0;
    std::uint32_t command1 = 0;
};

// 0x5C52E0: rank one person (index1) into the table; true when inserted.
bool top_six_submit(TopSix& t, const std::vector<Entity>& people,
                    std::uint32_t index1);
// 0x5C4C20: the full weekly rebuild over the four gangs.
TopSix top_six_rebuild(const std::vector<Entity>& people,
                       const std::array<GangSpecials, 4>& gangs);
// The table as the readers see it after the 0x6635D0 tick purge (dead
// slots compacted out, order kept).
std::vector<std::uint32_t> top_six_live(const TopSix& t,
                                        const std::vector<Entity>& people);

}  // namespace goc::core
